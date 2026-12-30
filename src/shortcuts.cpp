#include "shortcuts.hpp"
#include "hub_table.hpp"
#include "overlay.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <functional>
#include <map>
#include <iterator>
#include <queue>
#include <utility>

namespace meridian::detail {
namespace {
using U32 = std::uint32_t;
using U64 = std::uint64_t;
constexpr U32 none = UINT32_MAX;
// Bound symbolic preprocessing on dense graphs. The reverse-tree solver is
// always valid if the index cannot be built within these limits.
constexpr U32 max_nodes = 100'000, max_arcs = 500'000, max_triangles = 2'000'000;
constexpr U32 max_degree = 128;
constexpr U64 label_budget = 32ULL << 20;

struct Arc { NodeId high; U32 slot; };
struct Triangle { U32 left, right, result; };
struct Weights { Hop up, down; };

void improve(Hop& best, Hop candidate) noexcept {
    if (candidate.cost < best.cost ||
        (candidate.cost == best.cost && candidate.via < best.via))
        best = candidate;
}
void combine(Hop& best, const Hop& a, const Hop& b) noexcept {
    if (a.cost < UINT64_MAX - b.cost) improve(best, {a.via,a.cost + b.cost});
}

// Stable local edge ordinals, shared by all access/capacity metrics.
struct Exits {
    std::vector<std::array<LinkId,8>> links;
    std::vector<std::uint8_t> position;
    void build(NodeId n,std::span<const Link> edges) {
        if (edges.size()>32767) return;
        links.resize(n);
        for (auto& row:links) row.fill(no_link);
        position.resize(edges.size());
        for (LinkId i=0;i<edges.size();++i) {
            const auto& e=edges[i];
            if (e.from==e.to) continue;
            auto& row=links[e.from];
            auto slot=std::find(row.begin(),row.end(),no_link)-row.begin();
            if (slot>=7) { links.clear(); position.clear(); return; }
            row[slot]=i;
            position[i]=static_cast<std::uint8_t>(slot);
        }
    }
};

struct Label {
    U64 cost;
    LinkId via;
    U32 epoch;
    Hop hop() const { return {via,cost}; }
};
struct DestinationLabels {
    NodeId target = none;
    U32 epoch = 0;
    U64 last = 0;
    std::vector<Label> labels;
    DestinationLabels(U32 n,const Exits&) : labels(n) {}
    void reset(NodeId destination) {
        target = destination;
        if (++epoch == 0x80000000u) {
            for (auto& label : labels) label.epoch = 0;
            epoch = 1;
        }
    }
    bool done(NodeId u) const { return labels[u].epoch==epoch; }
    Hop read(NodeId u) const { return labels[u].hop(); }
    Hop initial(NodeId u) const {
        return labels[u].epoch==(epoch|0x80000000u)?read(u):Hop{};
    }
    void seed(NodeId u,Hop hop) { labels[u]={hop.cost,hop.via,epoch|0x80000000u}; }
    void assign(NodeId u, Hop hop) { labels[u] = {hop.cost,hop.via,epoch}; }
};

// An unfinished bit plus a distance and an edge id. In low-degree
// graphs the latter can be an ordinal in the source's adjacency row.
// The codec is selected only after proving a finite shortest-path bound.
// Longer non-simple candidates cannot improve any final label.
using U16=std::uint16_t;
template<class Word>
struct PackedLabels {
    static constexpr bool local=sizeof(Word)==2;
    static constexpr U32 bits=local?3u:15u;
    static constexpr U32 pending=local?0x8000u:0x80000000u,missing=pending-1;
    static constexpr U32 mask=(1u<<bits)-1,max_cost=(missing>>bits)-1;
    NodeId target=none;
    U64 last=0;
    std::vector<Word> values;
    const Exits& exits;
    PackedLabels(U32 n,const Exits& e):values(n,static_cast<Word>(none)),exits(e) {}
    void reset(NodeId destination) {
        if (target!=none) std::fill(values.begin(),values.end(),static_cast<Word>(none));
        target=destination;
    }
    U32 pack(Hop hop) const {
        if (hop.cost>max_cost) return missing;
        U32 id=mask;
        if (hop.via!=no_link) {
            if constexpr (local) id=exits.position[hop.via];
            else id=hop.via;
            assert(id<mask);
        }
        return (static_cast<U32>(hop.cost)<<bits)|id;
    }
    bool done(NodeId u) const { return !(values[u]&pending); }
    Hop read(NodeId u) const {
        const auto v=values[u]&missing;
        if (v==missing) return {};
        const auto via=v&mask;
        if constexpr (local) return {exits.links[u][via],v>>bits};
        else return {via==mask?no_link:via,v>>bits};
    }
    Hop initial(NodeId u) const { return read(u); }
    void seed(NodeId u,Hop hop) { values[u]=static_cast<Word>(pack(hop)|pending); }
    void assign(NodeId u,Hop hop) { values[u]=static_cast<Word>(pack(hop)); }
};
using CompactLabels=PackedLabels<U32>;
using LocalLabels=PackedLabels<U16>;
}

struct Topology {
    struct Endpoint { NodeId hub=none; U32 slot=none; };
    std::vector<Endpoint> endpoint;
    std::vector<std::vector<Arc>> up;
    std::vector<NodeId> order, parent;
    std::vector<U32> rank, direct;
    std::vector<Triangle> triangles;
    U32 arc_count=0;
    Exits exits;
    // Topology only. Eliminate a minimum-degree vertex, connect all surviving
    // neighbors, and remember the triangles that made those fill arcs possible.
    bool build(U32 n, std::span<const Link> links) {
        if (!n || n > max_nodes || links.size() > max_arcs) return false;
        std::vector<std::vector<NodeId>> adj(n);
        for (const auto& e : links) {
            if (e.from == e.to) continue;
            adj[e.from].push_back(e.to);
            adj[e.to].push_back(e.from);
        }
        using Candidate = std::pair<std::size_t,NodeId>;
        std::priority_queue<Candidate,std::vector<Candidate>,std::greater<>> heap;
        for (NodeId u = 0; u < n; ++u) {
            auto& a = adj[u];
            std::sort(a.begin(),a.end());
            a.erase(std::unique(a.begin(),a.end()),a.end());
            heap.emplace(a.size(),u);
        }
        rank.assign(n,none);
        order.reserve(n);
        up.resize(n);
        U32 arcs = 0;
        std::size_t triangle_count = 0;
        while (!heap.empty()) {
            const auto [degree,u] = heap.top();
            heap.pop();
            if (rank[u] != none || adj[u].size() != degree) continue;
            if (degree > max_degree || arcs + degree > max_arcs) return false;
            if (degree) triangle_count += degree * (degree-1)/2;
            if (triangle_count > max_triangles) return false;
            rank[u] = static_cast<U32>(order.size());
            order.push_back(u);
            auto& neighbors = adj[u];
            for (auto v : neighbors) {
                std::erase(adj[v],u);
                up[u].push_back({v,arcs++});
            }
            for (std::size_t i = 0; i < degree; ++i) {
                auto a = neighbors[i];
                for (auto j = i+1; j < degree; ++j) {
                    auto b = neighbors[j];
                    if (adj[a].size() > adj[b].size()) std::swap(b,a);
                    if (std::find(adj[a].begin(),adj[a].end(),b) == adj[a].end()) {
                        adj[a].push_back(b);
                        adj[b].push_back(a);
                    }
                    a = neighbors[i];
                }
            }
            for (auto v : neighbors) heap.emplace(adj[v].size(),v);
        }
        if (order.size() != n) return false;
        arc_count=arcs;
        parent.assign(n,none);
        U32 slot_id = 0;
        for (auto u : order) {
            std::sort(up[u].begin(),up[u].end(),[&](Arc a, Arc b) {
                return rank[a.high] < rank[b.high];
            });
            if (!up[u].empty()) parent[u] = up[u].front().high;
            for (auto& arc : up[u]) arc.slot = slot_id++;
        }
        auto lookup = [&](NodeId u, NodeId v) {
            const auto& list = up[u];
            auto it = std::lower_bound(list.begin(),list.end(),rank[v],
                [&](Arc a, U32 r) { return rank[a.high] < r; });
            assert(it != list.end() && it->high == v);
            return it->slot;
        };
        direct.reserve(links.size());
        for (const auto& e : links) {
            NodeId a = e.from, b = e.to;
            if (rank[a] > rank[b]) std::swap(a,b);
            direct.push_back(a == b ? none : lookup(a,b));
        }
        triangles.reserve(triangle_count);
        for (auto u : order) {
            auto& list = up[u];
            for (std::size_t i = 0; i < list.size(); ++i)
                for (auto j = i+1; j < list.size(); ++j)
                    triangles.push_back({list[i].slot,list[j].slot,
                        lookup(list[i].high,list[j].high)});
        }
        // An eliminated leaf with no lower neighbors has only one undirected
        // exit. It cannot be an internal vertex on a positive shortest path.
        // Factor its first or last edge out of the query. All such leaves
        // under a hub share the same ancestry and one destination profile.
        // Keep the weight slots and direct links in original numbering.
        std::vector<bool> has_lower(n);
        for (const auto& list:up)
            for (auto arc:list) has_lower[arc.high]=true;
        endpoint.resize(n);
        U32 size=0;
        for (NodeId u=0;u<n;++u)
            if (has_lower[u] || up[u].size()!=1) endpoint[u].hub=size++;
        for (NodeId u=0;u<n;++u) if (endpoint[u].hub==none) {
            const auto arc=up[u].front();
            endpoint[u]={endpoint[arc.high].hub,arc.slot};
        }
        if (size!=n) {
            std::vector<std::vector<Arc>> core(size);
            parent.assign(size,none);
            for (NodeId u=0;u<n;++u) {
                const auto [hub,slot]=endpoint[u];
                if (slot!=none) continue;
                auto& list=core[hub];
                list=std::move(up[u]);
                for (auto& arc:list) arc.high=endpoint[arc.high].hub;
                if (!list.empty()) parent[hub]=list.front().high;
            }
            up=std::move(core);
        } else endpoint.clear();
        if (endpoint.empty()) exits.build(n,links);
        return true;
    }
};

// Sparse two-hop cover in the same elimination order. A row contains
// paths up to a peak and from that peak down to the row's vertex. Both
// directions carry the first *original* link. No per-destination work.
struct HubLabels {
    struct Entry {
        U64 up,down;
        LinkId forward,reverse;
        NodeId peak;
    };
    using Row=std::vector<Entry>;
    std::vector<Row> rows;
    std::unique_ptr<HubTable> table;
    U64 bytes{},count{};
    static Hop join(Hop a,Hop b) noexcept {
        if (a.cost>=UINT64_MAX-b.cost) return {};
        return {a.cost?a.via:b.via,a.cost+b.cost};
    }
    static bool covers(Hop path,Hop wanted) noexcept {
        return path.cost<wanted.cost || (path.cost==wanted.cost && path.via<=wanted.via);
    }
    bool build(const Topology& shape,std::span<const Weights> weights,U64 limit,U64& work) {
        // Aligned ancestor rows are much faster to intersect for compact,
        // well-balanced road graphs. Long or high-cost chains use sparse
        // wide entries if those fit the remaining build budget.
        table=std::make_unique<HubTable>();
        if (table->build(shape,weights,limit,work)) {
            count=table->entries();
            bytes=table->bytes();
            return true;
        }
        table.reset();
        if (shape.up.size()>limit/sizeof(Row)) return false;
        rows.resize(shape.up.size());
        bytes=rows.capacity()*sizeof(Row);
        std::vector<Weights> scratch(rows.size());
        std::vector<NodeId> touched;
        Row result;
        for (auto it=shape.order.rbegin();it!=shape.order.rend();++it) {
            auto u=*it;
            if (!shape.endpoint.empty()) {
                if (shape.endpoint[u].slot!=none) continue;
                u=shape.endpoint[u].hub;
            }
            // A monotone path begins (or ends) at a higher neighbor.
            // That neighbor's labels have already been finalized.
            touched.clear();
            for (auto [v,i]:shape.up[u]) {
                if (rows[v].size()>work) return false;
                work-=rows[v].size();
                auto& w=weights[i];
                for (const auto& via:rows[v]) {
                    auto& d=scratch[via.peak];
                    auto up=join(w.up,{via.forward,via.up});
                    auto down=join({via.reverse,via.down},w.down);
                    if (!up.reachable() && !down.reachable()) continue;
                    if (!d.up.reachable() && !d.down.reachable()) touched.push_back(via.peak);
                    improve(d.up,up);
                    improve(d.down,down);
                }
            }
            result.clear();
            result.push_back({0,0,no_link,no_link,u});
            // Remove a direction only if an actual path through a higher
            // peak is at least as good, including the first-link tie.
            // The highest peak among optimal witnesses cannot be removed:
            // otherwise substitution would improve that witness or raise
            // its peak. Keep scratch intact until every witness is tested.
            for (auto v:touched) {
                auto [a,b]=scratch[v];
                if (rows[v].size()>work) return false;
                work-=rows[v].size();
                for (const auto& r:rows[v]) if (r.peak!=v) {
                    const auto& k=scratch[r.peak];
                    if (a.reachable() && covers(join(k.up,{r.reverse,r.down}),a)) a={};
                    if (b.reachable() && covers(join({r.forward,r.up},k.down),b)) b={};
                    if (!a.reachable() && !b.reachable()) break;
                }
                if (a.reachable() || b.reachable())
                    result.push_back({a.cost,b.cost,a.via,b.via,v});
            }
            for (auto v:touched) scratch[v]={};
            if (bytes>limit || result.size()>(limit-bytes)/sizeof(Entry)) return false;
            std::sort(result.begin(),result.end(),[](const Entry& a,const Entry& b) {
                return a.peak<b.peak;
            });
            rows[u]=result;
            count+=result.size();
            bytes+=rows[u].capacity()*sizeof(Entry);
            if (bytes>limit) return false;
        }
        return true;
    }
    Hop search(NodeId from,NodeId to) const noexcept {
        if (table) return table->search(from,to);
        const auto& a=rows[from];
        const auto& b=rows[to];
        Hop best;
        std::size_t i=0,j=0;
        while (i<a.size() && j<b.size()) {
            auto& x=a[i];
            auto& y=b[j];
            if (x.peak==y.peak) {
                improve(best,join({x.forward,x.up},{y.reverse,y.down}));
                ++i;++j;
            } else if (x.peak<y.peak) ++i;
            else ++j;
        }
        return best;
    }
};

struct Metric {
    const Topology& topology;
    RouteProfile key;
    // Loads strictly above the previous capacity and at most the next
    // capacity have exactly the same usable edge set on this graph.
    U32 min_units=1,max_units=UINT32_MAX;
    std::vector<Weights> weights;
    std::vector<DestinationLabels> wide;
    std::vector<CompactLabels> small;
    std::vector<LocalLabels> local;
    U64 byte_limit;
    bool compact=false, use_local=false;
    std::vector<U32> owner;
    std::vector<NodeId> stack;
    U32 max_profiles = 0;
    U32 used_profiles = 0;
    U64 clock = 0;
    bool dirty = true, overlay_dirty = true;
    Overlay overlay;
    std::unique_ptr<HubLabels> hubs;


    Metric(const Topology& shape,RouteProfile profile,U64 budget,
           std::span<const LinkId> hot,std::span<const Link> links)
        :topology(shape),key(profile),weights(shape.arc_count),byte_limit(budget),
         owner(shape.up.size(),none) {
        overlay.configure(hot,links);
    }

    bool accepts(RouteProfile profile) const noexcept {
        return profile.access==key.access && profile.units>=min_units && profile.units<=max_units;
    }
    void update_band(const std::map<U32,U32>& capacities) {
        auto it=capacities.lower_bound(key.units);
        max_units=it==capacities.end()?UINT32_MAX:it->first;
        min_units=it==capacities.begin()?1u:std::prev(it)->first+1;
    }
    void invalidate(LinkId id,Passage before,Passage after,RouteStats& stats) {
        auto weight=[&](Passage p) {
            return (p.access&key.access) && p.capacity>=key.units?p.ticks+p.penalty:0u;
        };
        if (weight(before)==weight(after)) return;
        if (overlay.excludes(id)) overlay_dirty=true;
        else {
            dirty=true;
            if (hubs) {
                --stats.hub_profiles;
                stats.hub_entries-=hubs->count;
                stats.hub_bytes-=hubs->bytes;
                hubs.reset();
            }
        }
    }
    void ready(std::span<const Link> links,RouteStats& stats) {
        if (dirty) customize(links,stats);
        if (!overlay_dirty) return;
        overlay.refresh(links,key);
        overlay_dirty=false;
        ++stats.overlay_refreshes;
    }

    // Any up/down path has a peak. Two passes fused in elimination order
    // bound both sides of every peak, even for disconnected directed graphs.
    // Costs of unavailable arcs are never included. The simpler bound by
    // (n-1)*max_edge is also safe for positive shortest paths.
    bool fits_local(U64 simple) const {
        if (topology.exits.links.empty()) return false;
        constexpr U32 limit=LocalLabels::max_cost;
        if (simple<=limit) return true;
        struct Legs { U32 up=0,down=0; };
        std::vector<Legs> longest(topology.up.size());
        for (auto u:topology.order) {
            auto start=longest[u];
            if (start.up+start.down>limit) return false;
            for (auto [v,i]:topology.up[u]) {
                auto& dest=longest[v];
                const auto& w=weights[i];
                if (w.up.reachable()) {
                    if (w.up.cost>limit) return false;
                    dest.up=std::max(dest.up,start.up+static_cast<U32>(w.up.cost));
                }
                if (w.down.reachable()) {
                    if (w.down.cost>limit) return false;
                    dest.down=std::max(dest.down,start.down+static_cast<U32>(w.down.cost));
                }
            }
        }
        return true;
    }
    // Every triangle connects two higher vertices through a lower one.
    // Both directions retain the first original link, including for ties.
    void customize(std::span<const Link> links, RouteStats& stats) {
        std::fill(weights.begin(),weights.end(),Weights{});
        U32 maximum=0;
        for (U32 i = 0; i < topology.direct.size(); ++i) {
            const auto& [from,to,p] = links[i];
            if (topology.direct[i] == none || overlay.excludes(i) || p.capacity<key.units || !(p.access & key.access)) continue;
            maximum=std::max(maximum,p.ticks+p.penalty);
            auto& w = weights[topology.direct[i]];
            improve(topology.rank[from] < topology.rank[to] ? w.up : w.down, {i, U64{p.ticks}+p.penalty});
        }
        for (auto [l,r,c] : topology.triangles) {
            combine(weights[c].up,weights[l].down,weights[r].up);
            combine(weights[c].down,weights[r].down,weights[l].up);
        }
        // The hot-link overlay has independent wide costs. Recheck the
        // bound before any changed base metric can reuse the old labels.
        const auto n=topology.up.size();
        auto simple=U64{maximum}*(topology.rank.size()-1);
        const bool local_ok=fits_local(simple);
        const bool next=local_ok || (links.size()<=CompactLabels::mask &&
                                     simple<=CompactLabels::max_cost);
        stats.label_capacity-=max_profiles;
        stats.compact_profiles-=compact;
        stats.local_profiles-=use_local;
        if (next!=compact || local_ok!=use_local) {
            wide.clear(); small.clear(); local.clear();
            compact=next;
            use_local=local_ok;
        }
        stats.compact_profiles+=compact;
        stats.local_profiles+=use_local;
        const auto bytes=use_local?sizeof(U16):compact?sizeof(U32):sizeof(Label);
        max_profiles=static_cast<U32>(std::min<U64>(n,byte_limit/(bytes*n)));
        assert(max_profiles);
        stats.label_capacity+=max_profiles;
        overlay.rebuild(static_cast<U32>(topology.rank.size()),links,key);
        overlay_dirty = true;
        used_profiles = 0;
        std::fill(owner.begin(),owner.end(),none);
        dirty = false;
        ++stats.customizations;
    }

    // In the filled graph every upward neighbor is an ancestor. A shortest
    // path can be represented as an upward part followed by a downward part.
    // Propagate the downward part from the destination to its ancestors,
    // then finish exact labels top-down. Other nodes are evaluated lazily.
    template<class Labels>
    void finalize(Labels& p, NodeId u, Hop initial, RouteStats& stats) {
        for (auto [v,slot] : topology.up[u]) {
            assert(p.done(v));
            combine(initial,weights[slot].up,p.read(v));
        }
        p.assign(u,initial);
        ++stats.label_updates;
    }
    template<class Labels>
    Labels& profile(std::vector<Labels>& profiles,NodeId dest, RouteStats& stats) {
        if (owner[dest] != none) return profiles[owner[dest]];
        U32 slot = used_profiles;
        if (slot < max_profiles) {
            if (slot == profiles.size()) profiles.emplace_back(static_cast<U32>(topology.up.size()),topology.exits);
            ++used_profiles;
        } else {
            const auto victim = std::min_element(profiles.begin(),profiles.end(),
                [](auto& a,auto& b) { return a.last < b.last; });
            if (victim->target != none) {
                owner[victim->target] = none;
                ++stats.profile_evictions;
            }
            slot = static_cast<U32>(victim - profiles.begin());
        }
        owner[dest] = slot;
        auto& p = profiles[slot];
        p.reset(dest);
        stack.clear();
        for (auto u = dest; u != none; u = topology.parent[u]) {
            stack.push_back(u);
            p.seed(u,{});
        }
        p.seed(dest,{no_link,0});
        for (auto u : stack) {
            for (auto [v,i] : topology.up[u]) {
                auto best=p.read(v);
                combine(best,weights[i].down,p.read(u));
                p.seed(v,best);
            }
        }
        // Only nodes in the destination's ancestor chain have a downward
        // path to it. Finish their upward alternatives lazily as needed.
        return p;
    }
    template<class Labels>
    Hop search(std::vector<Labels>& profiles,NodeId start, NodeId dest, RouteStats& stats) {
        auto& p=profile(profiles,dest,stats);
        p.last = ++clock;
        if (!p.done(start)) {
            stack.clear();
            for (auto u = start; u != none && !p.done(u); u = topology.parent[u])
                stack.push_back(u);
            for (auto it = stack.rbegin(); it != stack.rend(); ++it)
                finalize(p,*it,p.initial(*it),stats);
        }
        return p.read(start);
    }
    Hop search(NodeId start,NodeId dest,RouteStats& stats) {
        if (hubs) {
            ++stats.hub_queries;
            return hubs->search(start,dest);
        }
        if (use_local) return search(local,start,dest,stats);
        return compact?search(small,start,dest,stats):search(wide,start,dest,stats);
    }
    Hop solve(NodeId start,NodeId dest,RouteStats& stats) {
        ++stats.shortcut_queries;
        if (topology.endpoint.empty()) return overlay.resolve(start,dest,search(start,dest,stats));
        const auto a=topology.endpoint[start],b=topology.endpoint[dest];
        const auto entry=a.slot==none?Hop{no_link,0}:weights[a.slot].up;
        const auto exit=b.slot==none?Hop{no_link,0}:weights[b.slot].down;
        Hop best;
        if (entry.reachable() && exit.reachable()) {
            auto middle=a.hub==b.hub?Hop{no_link,0}:search(a.hub,b.hub,stats);
            if (middle.reachable()) {
                // The trimmed endpoints are distinct, outside the core,
                // and can contribute at most two additional original edges.
                best={entry.via!=no_link?entry.via:middle.via!=no_link?middle.via:exit.via,
                      entry.cost+middle.cost+exit.cost};
            }
        }
        // A frequent link can itself be a leaf's only connection. Its
        // overlay must always see original endpoints, even on a base miss.
        return overlay.resolve(start,dest,best);
    }
};

struct Shortcuts::Data {
    Topology topology;
    std::map<U32,U32> capacities;
    std::vector<Metric> metrics;
    std::vector<LinkId> frequent;
    bool same(std::span<const RouteProfile> profiles,std::span<const LinkId> hot) const {
        return std::equal(hot.begin(),hot.end(),frequent.begin(),frequent.end()) &&
            std::equal(profiles.begin(),profiles.end(),metrics.begin(),metrics.end(),
                [](const auto& profile,const auto& metric) {return profile==metric.key;});
    }
};

Shortcuts::Shortcuts() = default;
Shortcuts::~Shortcuts() = default;

bool Shortcuts::prepare(U32 n,std::span<const Link> links,std::span<const RouteProfile> profiles,
                        std::span<const LinkId> hot,RouteStats& stats) {
    if (!attempted_) {
        auto next=std::make_unique<Data>();
        if (next->topology.build(n,links)) {
            for (const auto& link:links) ++next->capacities[link.passage.capacity];
            stats.shortcut_arcs=next->topology.arc_count;
            stats.indexed_nodes=next->topology.up.size();
            stats.triangles=next->topology.triangles.size();
            data_=std::move(next);
        }
        attempted_=true;
    }
    if (!data_) return false;
    if (!data_->same(profiles,hot)) {
        std::vector<Metric> next;
        next.reserve(profiles.size());
        for (auto profile:profiles) {
            auto& m=next.emplace_back(data_->topology,profile,label_budget/profiles.size(),hot,links);
            m.update_band(data_->capacities);
        }
        data_->frequent.assign(hot.begin(),hot.end());
        data_->metrics.swap(next);
        stats.indexed_profiles=profiles.size();
        stats.label_capacity=stats.compact_profiles=stats.local_profiles=0;
        stats.hub_profiles=stats.hub_entries=stats.hub_bytes=0;
    }
    for (auto& m:data_->metrics) m.ready(links,stats);
    return true;
}

std::optional<Hop> Shortcuts::query(U32 n,std::span<const Link> links,NodeId start,NodeId dest,
                                    RouteProfile profile,RouteStats& stats) {
    if (!attempted_ && !prepare(n,links,{&profile,1},{},stats)) return std::nullopt;
    if (!data_) return std::nullopt;
    for (auto& metric:data_->metrics) {
        if (!metric.accepts(profile)) continue;
        if (profile.units!=metric.key.units) ++stats.equivalent_queries;
        metric.ready(links,stats);
        return metric.solve(start,dest,stats);
    }
    return std::nullopt;
}

bool Shortcuts::prepare_hubs(std::span<const Link> links,U64 max_bytes,RouteStats& stats) {
    if (!data_ || data_->metrics.empty() || stats.hub_bytes>max_bytes) return false;
    U64 work=256'000'000;
    std::vector<std::unique_ptr<HubLabels>> next(data_->metrics.size());
    auto left=max_bytes-stats.hub_bytes;
    for (std::size_t i=0;i<next.size();++i) {
        auto& m=data_->metrics[i];
        if (m.hubs) continue;
        m.ready(links,stats);
        auto h=std::make_unique<HubLabels>();
        if (!h->build(data_->topology,m.weights,left,work)) return false;
        left-=h->bytes;
        next[i]=std::move(h);
    }
    for (std::size_t i=0;i<next.size();++i) if (next[i]) {
        ++stats.hub_profiles;
        stats.hub_bytes+=next[i]->bytes;
        stats.hub_entries+=next[i]->count;
        data_->metrics[i].hubs=std::move(next[i]);
    }
    return true;
}
void Shortcuts::invalidate(LinkId id,Passage before,Passage after,RouteStats& stats) {
    if (!data_) return;
    if (before.capacity!=after.capacity) {
        auto& counts=data_->capacities;
        ++counts[after.capacity];
        auto old=counts.find(before.capacity);
        assert(old!=counts.end() && old->second);
        if (--old->second==0) counts.erase(old);
        for (auto& metric:data_->metrics) metric.update_band(counts);
    }
    for (auto& metric:data_->metrics) metric.invalidate(id,before,after,stats);
}
} // namespace meridian::detail
