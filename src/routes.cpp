#include <meridian/routes.hpp>
#include "shortcuts.hpp"
#include "direction_data.hpp"
#include "overlay.hpp"
#include "region_routes.hpp"
#include <algorithm>
#include <array>
#include <compare>
#include <functional>
#include <map>
#include <queue>
#include <span>
#include <stdexcept>
#include <utility>

namespace meridian {
namespace {
using Cost = std::uint64_t;
using Key = std::pair<NodeId, RouteProfile>;
using Entry = std::pair<Cost, NodeId>;
using Queue = std::priority_queue<Entry, std::vector<Entry>, std::greater<>>;

void validate(Passage p) {
    if (!p.ticks || p.penalty > UINT32_MAX - p.ticks)
        throw std::invalid_argument("path weight must be in [1,UINT32_MAX]");
}
Cost weight(Passage p, RouteProfile profile) {
    return p.capacity>=profile.units && (p.access & profile.access) ? p.ticks + p.penalty : UINT64_MAX;
}
// Static endpoints, mutable passages. Each direction owns one allocation:
// n+1 row offsets followed by consecutive IDs in original input order.
// Counts become row ends, then become row starts during reverse filling.
// Empty and isolated nodes need no special storage or pointer arithmetic.
class Adjacency {
    std::size_t base_{};
    std::vector<LinkId> data_;
public:
    void reset(NodeId nodes,std::size_t count) {
        base_=static_cast<std::size_t>(nodes)+1;
        data_.resize(base_+count);
    }
    void count(NodeId node) noexcept { ++data_[node]; }
    void prefix() noexcept {
        for (std::size_t i=1;i<base_;++i) data_[i]+=data_[i-1];
    }
    void put(NodeId node,LinkId edge) noexcept {
        data_[base_+(--data_[node])]=edge;
    }
    NodeId size() const noexcept {return static_cast<NodeId>(base_-1);}
    const LinkId* data() const noexcept {return data_.data();}
    std::span<const LinkId> operator[](NodeId node) const noexcept {
        return {data_.data()+base_+data_[node],data_[node+1]-data_[node]};
    }
};

struct Tree {
    std::uint64_t stamp{};
    std::vector<Cost> cost;
    std::vector<LinkId> via;
    Tree(NodeId n, NodeId dest) : cost(n, UINT64_MAX), via(n, no_link) {
        cost[dest] = 0;
    }
};
}

struct Routes::Impl {
    CowBlock<std::vector<Link>> storage;
    std::span<const Link> edges;
    Adjacency incoming, outgoing;
    std::map<Key, Tree> trees;
    // A small direct-mapped front for hot destinations. Pointers into
    // std::map survive insertion and repairs. Eviction retires the slot.
    struct Cached { Key key{}; Tree* tree=nullptr; };
    std::array<Cached,64> recent{};
    Cached& entry(const Key& key) noexcept {
        return recent[((key.first*0x9e3779b1u)^(key.second.access*0x85ebca6bu)^(key.second.units*0xc2b2ae35u))>>26];
    }
    std::uint32_t limit;
    RouteStats counters;
    std::uint64_t clock = 0;
    std::vector<NodeId> broken;
    Queue pending;
    detail::Shortcuts index;
    detail::RegionRoutes regions;
    std::vector<detail::Binding> directions;

    bool bind(std::vector<detail::Binding> next) {
        std::uint64_t bytes=0,ready=0;
        for (auto& b:next) {
            if (!b.data || b.data->source.size()!=incoming.size() || b.data->edges.size()!=edges.size())
                return false;
            const auto& tab=*b.data;
            b.differences=0;
            for (LinkId i=0;i<edges.size();++i) {
                const auto& a=tab.edges[i];
                const auto& e=edges[i];
                if (a.from!=e.from || a.to!=e.to) return false;
                b.differences+=tab.weight(e.passage)!=a.cost;
            }
            if (tab.bytes>UINT64_MAX-bytes) return false;
            bytes+=tab.bytes;
            ready+=!b.differences;
        }
        counters.direction_tables=next.size();
        counters.active_tables=ready;
        counters.direction_bytes=bytes;
        directions.swap(next);
        return true;
    }
    void recheck(LinkId edge,Passage before,Passage after) noexcept {
        for (auto& b:directions) {
            const auto& tab=*b.data;
            const auto expected=tab.edges[edge].cost;
            const bool was=tab.weight(before)==expected,is=tab.weight(after)==expected;
            if (is==was) continue;
            if (is) {
                if (--b.differences==0) ++counters.active_tables;
            } else if (b.differences++==0) --counters.active_tables;
        }
    }

    Impl(std::uint32_t n, std::vector<Link> links, std::uint32_t max_trees)
        : storage(std::in_place,std::move(links)),edges(storage.read()),limit(max_trees) {
        if (!n || !limit || edges.size() > no_link)
            throw std::invalid_argument("invalid graph dimensions");
        incoming.reset(n,edges.size());
        outgoing.reset(n,edges.size());
        for (LinkId i = 0; i < edges.size(); ++i) {
            const auto& link = edges[i];
            if (link.from >= n || link.to >= n) throw std::out_of_range("link endpoint");
            validate(link.passage);
            outgoing.count(link.from);
            incoming.count(link.to);
        }
        incoming.prefix();
        outgoing.prefix();
        for (auto k=edges.size();k>0;--k) {
            const auto i=static_cast<LinkId>(k-1);
            outgoing.put(edges[i].from,i);
            incoming.put(edges[i].to,i);
        }
    }

    bool relax(Tree& t, LinkId id, RouteProfile mask) {
        const auto& [from, to, passage] = edges[id];
        const auto w = weight(passage, mask);
        if (w == UINT64_MAX || t.cost[to] == UINT64_MAX) return false;
        // A positive shortest path uses at most n-1 edges of at most 32 bits each.
        const auto candidate = w + t.cost[to];
        if (candidate > t.cost[from]) return false;
        if (candidate == t.cost[from]) {
            if (id >= t.via[from]) return false;
            t.via[from] = id; // Upstream distances and local ties are unchanged.
        } else {
            t.cost[from] = candidate;
            t.via[from] = id;
            pending.emplace(candidate, from);
        }
        return true;
    }

    void propagate(Tree& t, RouteProfile mask) {
        while (!pending.empty()) {
            const auto [cost, node] = pending.top();
            pending.pop();
            if (cost != t.cost[node]) continue;
            ++counters.expanded_nodes;
            for (auto id : incoming[node]) relax(t, id, mask);
        }
    }

    void repair(Tree& t, LinkId id, Passage before, RouteProfile mask) {
        const auto from = edges[id].from;
        const auto old = weight(before, mask), now = weight(edges[id].passage, mask);
        if (old == now) return;
        if (now < old) {
            if (!relax(t, id, mask)) return;
        } else {
            if (t.via[from] != id) return;
            // Remove just the reverse subtree using this link. Seed a new
            // search from its boundary, including any still-usable edited link.
            broken.clear();
            broken.push_back(from);
            for (std::size_t i = 0; i < broken.size(); ++i) {
                const NodeId u = broken[i];
                t.cost[u] = UINT64_MAX;
                t.via[u] = no_link;
                for (auto back : incoming[u]) {
                    const auto pred = edges[back].from;
                    if (t.via[pred] == back) broken.push_back(pred);
                }
            }
            counters.invalidated_nodes += broken.size();
            for (auto u : broken)
                for (auto out : outgoing[u]) relax(t, out, mask);
        }
        ++counters.repaired_trees;
        propagate(t, mask);
    }
};

Routes::Routes(std::uint32_t n, std::vector<Link> links, std::uint32_t limit)
    : impl_(std::make_unique<Impl>(n, std::move(links), limit)) {}
Routes::~Routes() = default;
Routes::Routes(Routes&&) noexcept = default;
Routes& Routes::operator=(Routes&&) noexcept = default;
std::uint32_t Routes::nodes() const noexcept {
    return impl_->incoming.size();
}
std::span<const Link> Routes::links() const noexcept { return impl_->edges; }
CowBlock<std::vector<Link>> Routes::freeze_links() const noexcept {return impl_->storage;}
LinkRows Routes::incoming() const noexcept {return LinkRows(nodes(),impl_->incoming.data());}
LinkRows Routes::outgoing() const noexcept {return LinkRows(nodes(),impl_->outgoing.data());}
RouteStats Routes::stats() const noexcept { return impl_->counters; }
RegionStats Routes::region_stats() const noexcept { return impl_->regions.stats(); }
bool Routes::prepare_regions(std::span<const NodeId> sizes,std::span<const RouteProfile> profiles,
                             RegionOptions options,Executor* workers) {
    return impl_->regions.prepare(*this,sizes,profiles,options,workers);
}

bool Routes::prepare_shortcuts(std::uint32_t access, std::span<const LinkId> frequent) {
    if (!access) return false;
    return prepare_profiles(std::array{RouteProfile{access,1}},frequent);
}

bool Routes::prepare_profiles(std::span<const RouteProfile> profiles,std::span<const LinkId> frequent) {
    if (profiles.empty() || profiles.size()>max_route_profiles)
        throw std::invalid_argument("invalid profile count");
    for (auto it=profiles.begin();it!=profiles.end();++it) {
        if (!it->access || !it->units || std::find(profiles.begin(),it,*it)!=it)
            throw std::invalid_argument("invalid or repeated route profile");
    }
    auto& p = *impl_;
    if (frequent.size() > detail::Overlay::limit) throw std::invalid_argument("overlay size");
    for (auto it = frequent.begin(); it != frequent.end(); ++it) {
        if (*it >= p.edges.size() || std::find(frequent.begin(),it,*it) != it)
            throw std::invalid_argument("invalid overlay link");
    }
    return p.index.prepare(nodes(),p.edges,profiles,frequent,p.counters);
}

bool Routes::prepare_hubs(std::uint64_t bytes) {
    return impl_->index.prepare_hubs(impl_->edges,bytes,impl_->counters);
}
Hop Routes::next(NodeId start, NodeId dest, std::uint32_t mask, std::uint32_t units) {
    if (!units) throw std::invalid_argument("zero capacity request");
    if (start >= nodes() || dest >= nodes()) throw std::out_of_range("route endpoint");
    if (start == dest) return {no_link, 0};
    if (!mask) return {};
    auto& p = *impl_;
    const Key key{dest,{mask,units}};
    if (p.regions.active())
        if (auto result=p.regions.query(*this,start,dest,key.second)) return *result;
    auto& cached=p.entry(key);
    if (cached.tree && cached.key==key) {
        auto& tree=*cached.tree;
        tree.stamp=++p.clock;
        ++p.counters.hits;
        return {tree.via[start],tree.cost[start]};
    }
    auto it = p.trees.find(key);
    if (it == p.trees.end()) {
        if (p.index.initiated() || (p.trees.size() >= p.limit && nodes() >= 64)) {
            if (auto result = p.index.query(nodes(),p.edges,start,dest,key.second,p.counters))
                return *result;
        }
        if (p.trees.size() >= p.limit) {
            auto victim = std::min_element(p.trees.begin(), p.trees.end(),
                [](const auto& a, const auto& b) { return a.second.stamp < b.second.stamp; });
            auto& slot=p.entry(victim->first);
            if (slot.tree==&victim->second) slot.tree=nullptr;
            p.trees.erase(victim);
            ++p.counters.evictions;
        }
        it = p.trees.try_emplace(key, nodes(), dest).first;
        p.pending.emplace(0, dest);
        p.propagate(it->second, key.second);
        ++p.counters.builds;
    } else {
        ++p.counters.hits;
    }
    auto& t = it->second;
    cached={key,&t};
    t.stamp = ++p.clock;
    return {t.via[start], t.cost[start]};
}

bool Routes::set_directions(std::span<const DirectionTable> tables) {
    std::vector<detail::Binding> bindings;
    bindings.reserve(tables.size());
    for (const auto& t:tables) bindings.push_back({t.data_,0});
    return impl_->bind(std::move(bindings));
}
void Routes::inherit_directions(const Routes& old) {
    if (!old.impl_->directions.empty()) impl_->bind(old.impl_->directions);
}
LinkId Routes::first_link(NodeId start,NodeId dest,std::uint32_t mask,std::uint32_t units) {
    auto& p=*impl_;
    if (p.counters.active_tables) for (const auto& b:p.directions) {
        if (b.differences || b.data->profile!=RouteProfile{mask,units}) continue;
        if (auto id=b.data->get(start,dest)) {
            ++p.counters.direction_queries;
            return *id;
        }
    }
    const auto& slot=p.entry({dest,{mask,units}});
    // A cached key validates the destination and profile. Keep this hot
    // path independent of the larger search, and avoid touching distances.
    if (!p.regions.active() && slot.tree && slot.key.first==dest && slot.key.second.access==mask &&
            slot.key.second.units==units && start<nodes() && start!=dest) {
        slot.tree->stamp=++p.clock;
        ++p.counters.hits;
        return slot.tree->via[start];
    }
    return next(start,dest,mask,units).via;
}

detail::DirectionCursor Routes::direct_table() noexcept {
    auto& p=*impl_;
    if (p.counters.active_tables)
        for (const auto& b:p.directions) if (!b.differences)
            return {b.data.get(),&p.counters.direction_queries};
    return {};
}
void Routes::change(LinkId id, Passage passage) {
    auto& p = *impl_;
    if (id>=p.edges.size()) throw std::out_of_range("link");
    validate(passage);
    const auto before = p.edges[id].passage;
    if (before == passage) return;
    auto& writable=p.storage.edit();
    p.edges=writable;
    p.index.invalidate(id,before,passage,p.counters);
    if (p.regions.active()) p.regions.invalidate(writable[id],passage);
    p.recheck(id,before,passage);
    writable[id].passage = passage;
    for (auto& [key, tree] : p.trees) p.repair(tree, id, before, key.second);
}
} // namespace meridian
