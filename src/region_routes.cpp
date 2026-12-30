#include "region_routes.hpp"
#include <meridian/executor.hpp>
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

namespace meridian::detail {
namespace {
using U32=std::uint32_t;
using Cost=std::uint64_t;
constexpr U32 none=UINT32_MAX;
constexpr Cost inf=UINT64_MAX;

Cost weight(Passage p,RouteProfile mask) noexcept {
    return (p.access&mask.access) && p.capacity>=mask.units ? p.ticks+p.penalty : inf;
}
// The joined legs need not form a simple path. Never let a long detour
// wrap around and beat a representable shortest path.
Cost sum(Cost a,Cost b) noexcept {return b>=inf-a?inf:a+b;}
void improve(Hop& best,Cost cost,LinkId via) noexcept {
    if (cost<best.cost || (cost==best.cost && cost!=inf && via<best.via)) best={via,cost};
}

struct Node {
    U32 part,gate=none;
};
struct Part {
    U32 begin,end,first,last; // half-open node and gate intervals
    std::size_t base;
    U32 width() const noexcept {return end-begin;}
    std::size_t column(U32 g) const noexcept {return base+std::size_t{g-first}*width();}
};
struct Gate {
    NodeId node;
    U32 begin,end; // incoming inter-region links
};

struct Labels {
    std::vector<Cost> costs;
    std::vector<LinkId> edges;
    void resize(std::size_t n) {costs.resize(n);edges.resize(n);}
    Hop get(std::size_t i) const noexcept {return {edges[i],costs[i]};}
};

// Indexed decrease-key heap. A node is inserted on its first finite
// label. All arcs are positive, so a settled node never needs reinsertion.
// Equal distances only update the original edge, never the heap order.
struct Search {
    std::vector<U32> queue,where;
    Cost* costs{};
    LinkId* edges{};
    U32 size{};
    void resize(U32 n) {queue.resize(n);where.resize(n);}
    void reset(Labels& labels,std::size_t offset,U32 count) {
        size=0;
        costs=labels.costs.data()+offset;
        edges=labels.edges.data()+offset;
        std::fill_n(costs,count,inf);
        std::fill_n(edges,count,no_link);
    }
    void put(U32 pos,U32 node) noexcept {
        queue[pos]=node;
        where[node]=pos;
    }
    void relax(U32 node,Cost cost,LinkId edge) noexcept {
        const auto old=costs[node];
        if (cost==inf || cost>old) return;
        if (cost==old) {
            edges[node]=std::min(edges[node],edge);
            return;
        }
        costs[node]=cost;
        edges[node]=edge;
        auto i=old==inf?size++:where[node];
        while (i) {
            const auto parent=(i-1)/2;
            if (costs[queue[parent]]<=cost) break;
            put(i,queue[parent]);
            i=parent;
        }
        put(i,node);
    }
    U32 pop() noexcept {
        const auto result=queue.front();
        const auto node=queue[--size];
        U32 i=0;
        while (i<size/2) {
            auto child=i*2+1;
            if (child+1<size && costs[queue[child+1]]<costs[queue[child]]) ++child;
            if (costs[node]<=costs[queue[child]]) break;
            put(i,queue[child]);
            i=child;
        }
        put(i,node);
        return result;
    }
};

void local(const Routes& graph,RouteProfile profile,const Part& part,NodeId target,
           Labels& out,std::size_t base,Search& work) {
    const auto edges=graph.links();
    const auto in=graph.incoming();
    work.reset(out,base,part.width());
    work.relax(target-part.begin,0,no_link);
    while (work.size) {
        const auto u=work.pop();
        const auto cost=work.costs[u];
        for (const auto id:in.at(u+part.begin)) {
            const auto& e=edges[id];
            if (e.from<part.begin || e.from>=part.end) continue;
            const auto w=weight(e.passage,profile);
            if (w!=inf) work.relax(e.from-part.begin,cost+w,id);
        }
    }
}

struct Row {
    U32 prev,next;
    NodeId target=none;
    Cost direct_epoch{},global_epoch{};
};
struct Metric {
    RouteProfile profile;
    Cost epoch=1;
    std::vector<Cost> local_epoch;
    std::vector<U32> dirty;
    std::vector<std::uint8_t> queued;
    std::vector<Row> rows;
    std::vector<U32> slots;
    U32 oldest{};
    Labels data;

    void init(RouteProfile p,U32 parts,U32 nodes,U32 capacity,std::size_t labels) {
        profile=p;
        local_epoch.resize(parts,1);
        dirty.resize(parts);
        queued.resize(parts);
        rows.resize(capacity);
        slots.assign(nodes,none);
        for (U32 i=0;i<capacity;++i) rows[i]={i?i-1:capacity-1,i+1==capacity?0:i+1};
        data.resize(labels);
    }
    U32 pending{};
    void changed(U32 beg,U32 end) noexcept {
        if (++epoch==0) {
            for (auto& row:rows) row.direct_epoch=row.global_epoch=0;
            std::fill(local_epoch.begin(),local_epoch.end(),1);
            epoch=1;
        }
        if (beg!=end) return;
        local_epoch[beg]=epoch;
        if (!queued[beg]) {
            queued[beg]=1;
            dirty[pending++]=beg;
        }
    }

    // Each profile has a circular LRU. rows[oldest].prev is most recent.
    U32 touch(NodeId target,RegionStats& stats) noexcept {
        auto& slot=slots[target];
        if (slot==none) {
            ++stats.builds;
            slot=oldest;
            auto& r=rows[slot];
            if (r.target!=none) {
                ++stats.evictions;
                slots[r.target]=none;
            }
            r.target=target;
            r.direct_epoch=r.global_epoch=0;
        } else ++stats.hits;
        auto& r=rows[slot];
        if (slot==oldest) oldest=r.next;
        else if (r.next!=oldest) {
            rows[r.prev].next=r.next;
            rows[r.next].prev=r.prev;
            r.next=oldest;
            r.prev=rows[oldest].prev;
            rows[r.prev].next=slot;
            rows[oldest].prev=slot;
        }
        return slot;
    }
};

// Account for array payload, including the query heap and cache metadata.
// The multiplication check precedes all potentially large allocations.
struct Budget {
    std::uint64_t left;
    bool take(std::size_t count,std::uint64_t bytes) noexcept {
        if (count && bytes>left/count) return false;
        left-=count*bytes;
        return true;
    }
};
} // namespace

struct RegionRoutes::Index {
    RegionStats stats;
    std::vector<Node> nodes;
    std::vector<Part> parts;
    std::vector<Gate> gates;
    std::vector<LinkId> crossings;
    std::array<Metric,max_route_profiles> metrics;
    std::size_t locals{},stride{};
    Search scratch;

    bool layout(const Routes& graph,std::span<const NodeId> sizes,U32 count,RegionOptions options) {
        const auto n=graph.nodes();
        const U32 capacity=std::min(options.destinations,n);
        Budget budget{options.max_bytes};
        if (!budget.take(n,sizeof(Node)+count*sizeof(U32)) ||
            !budget.take(sizes.size(),sizeof(Part)+count*(sizeof(Cost)+sizeof(U32)+1)) ||
            !budget.take(capacity,count*sizeof(Row))) return false;

        nodes.resize(n);
        parts.resize(sizes.size());
        U32 width=0,begin=0;
        for (U32 i=0;i<parts.size();++i) {
            width=std::max(width,sizes[i]);
            const auto end=begin+sizes[i];
            parts[i]={begin,end,0,0,0};
            for (auto u=begin;u<end;++u) nodes[u].part=i;
            begin=end;
        }
        // Closed edges still define gates. Opening one must never require
        // a topology change or an unbudgeted allocation.
        U32 links=0;
        for (const auto& edge:graph.links()) if (nodes[edge.from].part!=nodes[edge.to].part) {
            nodes[edge.from].gate=nodes[edge.to].gate=0;
            ++links;
        }
        U32 total=0;
        for (auto& p:parts) {
            p.first=total;
            for (auto u=p.begin;u<p.end;++u) if (nodes[u].gate!=none) nodes[u].gate=total++;
            p.last=total;
            p.base=locals;
            const auto length=std::uint64_t{p.width()}*(p.last-p.first);
            if (length>std::numeric_limits<std::size_t>::max()-locals) return false;
            locals+=static_cast<std::size_t>(length);
        }
        const auto heap=std::max(width,total);
        const auto entry=count*(sizeof(Cost)+sizeof(LinkId));
        if (!budget.take(total,sizeof(Gate)) || !budget.take(links,sizeof(LinkId)) ||
            !budget.take(heap,2*sizeof(U32)) || !budget.take(locals,entry)) return false;
        const auto span=std::uint64_t{width}+total;
        if (span>(std::numeric_limits<std::size_t>::max()-locals)/capacity ||
            !budget.take(capacity,span*entry)) return false;
        stride=static_cast<std::size_t>(span);
        gates.resize(total);
        crossings.resize(links);
        scratch.resize(heap);
        const auto in=graph.incoming();
        const auto edges=graph.links();
        U32 cursor=0;
        for (NodeId u=0;u<n;++u) if (nodes[u].gate!=none) {
            auto& g=gates[nodes[u].gate];
            g.node=u;
            g.begin=cursor;
            for (auto id:in.at(u))
                if (nodes[edges[id].from].part!=nodes[u].part) crossings[cursor++]=id;
            g.end=cursor;
        }
        stats={static_cast<U32>(parts.size()),total,links,count,capacity,options.max_bytes-budget.left};
        return true;
    }

    void precalculate(const Routes& graph,Metric& m,const Part& p,Search& work) const {
        for (U32 g=p.first;g<p.last;++g)
            local(graph,m.profile,p,gates[g].node,m.data,p.column(g),work);
    }
    void init(const Routes& graph,std::span<const RouteProfile> profiles,Executor* workers) {
        for (U32 j=0;j<stats.profiles;++j)
            metrics[j].init(profiles[j],stats.regions,graph.nodes(),stats.destinations,
                            locals+stride*stats.destinations);
        auto build=[&](U32,Range range) {
            Search work;
            for (auto i=range.begin;i<range.end;++i) {
                const auto& p=parts[i];
                if (p.first==p.last) continue;
                work.resize(p.width());
                for (U32 j=0;j<stats.profiles;++j) precalculate(graph,metrics[j],p,work);
            }
        };
        if (workers) workers->run(stats.regions,1,build);
        else build(0,{0,stats.regions});
    }

    // Reverse search on the gate graph. Real crossings retain their
    // edge ID. A virtual intra-region arc stores the first original ID
    // of that leg. We never sum over all global nodes for a new target.
    void overlay(const Routes& graph,Metric& m,const Part& home,std::size_t direct,std::size_t base) {
        if (!stats.gates) return;
        ++stats.gate_searches;
        scratch.reset(m.data,base,stats.gates);
        for (U32 g=home.first;g<home.last;++g) {
            auto init=m.data.get(direct+(gates[g].node-home.begin));
            scratch.relax(g,init.cost,init.via);
        }
        const auto edges=graph.links();
        while (scratch.size) {
            const auto id=scratch.pop();
            const auto cost=scratch.costs[id];
            const auto& g=gates[id];
            for (U32 k=g.begin;k<g.end;++k) {
                const auto via=crossings[k];
                const auto& e=edges[via];
                scratch.relax(nodes[e.from].gate,sum(cost,weight(e.passage,m.profile)),via);
            }
            const auto& p=parts[nodes[g.node].part];
            const auto column=p.column(id);
            for (U32 other=p.first;other<p.last;++other) if (other!=id) {
                const auto hop=m.data.get(column+(gates[other].node-p.begin));
                scratch.relax(other,sum(cost,hop.cost),hop.via);
            }
        }
    }
    Hop query(const Routes& graph,Metric& m,NodeId from,NodeId dest) {
        ++stats.queries;
        for (U32 i=0;i<m.pending;++i) {
            auto part=m.dirty[i];
            precalculate(graph,m,parts[part],scratch);
            ++stats.region_rebuilds;
            m.queued[part]=0;
        }
        m.pending=0;
        const auto slot=m.touch(dest,stats);
        auto& row=m.rows[slot];
        const auto region=nodes[dest].part;
        const auto& home=parts[region];
        const auto base=locals+slot*stride;
        auto direct=base+stats.gates;
        if (nodes[dest].gate!=none) direct=home.column(nodes[dest].gate);
        else if (row.direct_epoch!=m.local_epoch[region]) {
            local(graph,m.profile,home,dest,m.data,direct,scratch);
            row.direct_epoch=m.local_epoch[region];
            ++stats.target_rebuilds;
        }
        if (row.global_epoch!=m.epoch) {
            overlay(graph,m,home,direct,base);
            row.global_epoch=m.epoch;
        }
        const auto u=nodes[from];
        if (u.gate!=none) return m.data.get(base+u.gate);
        const auto& p=parts[u.part];
        const auto offset=from-p.begin;
        Hop best=u.part==region?m.data.get(direct+offset):Hop{};
        // Even a trip to a neighbor may benefit from leaving the region.
        for (U32 g=p.first;g<p.last;++g) {
            const auto hop=m.data.get(p.column(g)+offset);
            improve(best,sum(hop.cost,m.data.costs[base+g]),hop.via);
        }
        return best;
    }
};

RegionRoutes::RegionRoutes() noexcept=default;
RegionRoutes::~RegionRoutes()=default;
RegionStats RegionRoutes::stats() const noexcept {return index_?index_->stats:RegionStats{};}

bool RegionRoutes::prepare(const Routes& graph,std::span<const NodeId> sizes,
                           std::span<const RouteProfile> profiles,RegionOptions options,Executor* workers) {
    if (sizes.empty() && profiles.empty()) {
        index_.reset();
        return true;
    }
    if (!options.destinations || profiles.empty() || profiles.size()>max_route_profiles)
        throw std::invalid_argument("invalid region routing limits");
    for (auto it=profiles.begin();it!=profiles.end();++it)
        if (!it->access || !it->units || std::find(profiles.begin(),it,*it)!=it)
            throw std::invalid_argument("invalid or repeated region profile");
    U32 rest=graph.nodes();
    for (auto n:sizes) {
        if (!n || n>rest) throw std::invalid_argument("invalid region extent");
        rest-=n;
    }
    if (rest) throw std::invalid_argument("incomplete region layout");
    auto next=std::make_unique<Index>();
    if (!next->layout(graph,sizes,static_cast<U32>(profiles.size()),options)) return false;
    next->init(graph,profiles,workers);
    index_.swap(next);
    return true;
}
std::optional<Hop> RegionRoutes::query(const Routes& graph,NodeId from,NodeId dest,RouteProfile profile) {
    auto& p=*index_;
    for (U32 j=0;j<p.stats.profiles;++j) {
        auto& m=p.metrics[j];
        if (profile==m.profile) return p.query(graph,m,from,dest);
    }
    return std::nullopt;
}
void RegionRoutes::invalidate(const Link& edge,Passage next) noexcept {
    auto& p=*index_;
    for (U32 j=0;j<p.stats.profiles;++j) {
        auto& m=p.metrics[j];
        if (weight(edge.passage,m.profile)!=weight(next,m.profile))
            m.changed(p.nodes[edge.from].part,p.nodes[edge.to].part);
    }
}
} // namespace meridian::detail
