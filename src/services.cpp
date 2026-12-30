#include "services.hpp"
#include <algorithm>
#include <functional>
#include <map>
#include <numeric>
#include <queue>
#include <stdexcept>
#include <utility>

namespace meridian {
using U32=std::uint32_t;
using U64=std::uint64_t;

bool Timetable::valid(std::size_t links) const noexcept {
    if (routing!=ServiceRouting::fixed_cost && routing!=ServiceRouting::earliest) return false;
    if (lines.empty()) return routing==ServiceRouting::fixed_cost;
    if (lines.size()>links) return false;
    U64 total=0;
    LinkId last=no_link;
    for (const auto& l:lines) {
        if (l.link>=links || l.link==no_link || (last!=no_link && l.link<=last) ||
            !l.period || l.offsets.empty() || l.offsets.size()>l.period) return false;
        total+=l.offsets.size();
        if (total>UINT32_MAX || l.offsets.back()>=l.period ||
            std::adjacent_find(l.offsets.begin(),l.offsets.end(),std::greater_equal<>())!=l.offsets.end())
            return false;
        last=l.link;
    }
    return true;
}

namespace detail {
namespace {
using Item=std::pair<Tick,U32>;
using Heap=std::priority_queue<Item,std::vector<Item>,std::greater<>>;
bool accepts(const Passage& p,RouteProfile profile) {
    return (p.access&profile.access)!=0 && p.capacity>=profile.units;
}
// Use (start mod period + elapsed mod period) to stay exact even for
// queries near UINT64_MAX. The route cost itself is a relative duration.
U32 phase(const Departures& line,Tick at,Tick elapsed) {
    return static_cast<U32>((at%line.period+elapsed%line.period)%line.period);
}
Tick wait_for(const Departures& line,Tick at,Tick elapsed) {
    const auto p=phase(line,at,elapsed);
    const auto& d=line.offsets;
    const auto i=std::lower_bound(d.begin(),d.end(),p);
    return i==d.end()?Tick{line.period}-p+d.front():*i-p;
}
Tick rewind_by(const Departures& line,Tick at,Tick elapsed) {
    const auto p=phase(line,at,elapsed);
    const auto& d=line.offsets;
    const auto i=std::upper_bound(d.begin(),d.end(),p);
    return i==d.begin()?Tick{line.period}+p-d.back():p-i[-1];
}
} // namespace

struct ScheduledRoutes::Search {
    using Key=std::pair<NodeId,RouteProfile>;
    struct Profile {
        U64 stamp{};
        std::vector<Tick> cost,approach;
        std::vector<LinkId> via;
        std::vector<Hop> roads;
        U64 bytes() const noexcept {
            return (cost.capacity()+approach.capacity())*sizeof(Tick)+
                   via.capacity()*sizeof(LinkId)+roads.capacity()*sizeof(Hop);
        }
    };
    const ScheduledRoutes& owner;
    std::span<const Link> edges;
    LinkRows incoming,outgoing;
    std::map<Key,Profile> trees;
    ServiceStats counters{};
    U32 nodes,capacity=0,states=0;
    U64 stamp=0;

    Search(const ScheduledRoutes& service,const Routes& graph,U32 limit)
        :owner(service),edges(graph.links()),incoming(graph.incoming()),outgoing(graph.outgoing()),
         nodes(graph.nodes()) {
        // Time expansion is bounded even when relatively prime service
        // periods have a very large least common multiple.
        constexpr U64 max_phases=512,max_states=524288,max_scans=4'000'000;
        constexpr U64 budget=32u<<20;
        U64 phases=1;
        for (const auto& line:owner.table_.lines) {
            phases=phases/std::gcd(phases,U64{line.period})*line.period;
            if (phases>max_phases) break;
        }
        const auto k=owner.table_.lines.size();
        if (phases<=max_phases && k<=8 && (k+1)*nodes<=max_states &&
            (k+1)*edges.size()<=max_scans && (k+1)<phases) {
            counters.phases=static_cast<U32>(phases);
            counters.stops=static_cast<U32>(k);
            const U64 bytes=(k+1)*nodes*sizeof(Hop)+k*phases*sizeof(Tick);
            capacity=static_cast<U32>(std::min<U64>(limit,budget/bytes));
        } else if (phases<=max_phases && nodes*phases<=max_states &&
                   edges.size()*phases<=max_scans) {
            counters.phases=static_cast<U32>(phases);
            states=counters.phases*nodes;
            const U64 bytes=states*(2*sizeof(Tick)+sizeof(LinkId));
            capacity=static_cast<U32>(std::min<U64>(limit,budget/bytes));
        }
        if (!capacity) counters.phases=states=0;
    }
    const Departures* get(LinkId id) const noexcept {
        const auto i=owner.index_[id];
        return i==no_link?nullptr:&owner.table_.lines[i];
    }

    // With a few scheduled edges the repeating part of the graph can be
    // reduced to their stops. Removing every such edge leaves a static
    // ground network. The first service on any itinerary is preceded by
    // a shortest ordinary approach (earlier readiness never hurts).
    void ground(NodeId target,RouteProfile profile,Profile& tree,U32 column) const {
        const auto stride=counters.stops+1;
        auto access=[&](NodeId v)->Hop& {return tree.roads[v*stride+column];};
        Heap q;
        access(target)={no_link,0};
        q.emplace(0,target);
        while (!q.empty()) {
            auto [dist,v]=q.top();
            q.pop();
            if (access(v).cost!=dist) continue;
            for (auto id:incoming.at(v)) {
                if (get(id)) continue;
                const auto& e=edges[id];
                if (!accepts(e.passage,profile)) continue;
                auto& item=access(e.from);
                const auto cost=dist+e.passage.ticks;
                if (cost<item.cost) {
                    item={id,cost};
                    q.emplace(cost,e.from);
                } else if (cost==item.cost) item.via=std::min(item.via,id);
            }
        }
    }
    Profile condensed(NodeId target,RouteProfile profile) const {
        const auto& lines=owner.table_.lines;
        const U32 k=counters.stops,period=counters.phases;
        Profile tree;
        tree.roads.resize(nodes*(k+1));
        ground(target,profile,tree,k);
        for (U32 j=0;j<k;++j) ground(edges[lines[j].link].from,profile,tree,j);
        // State (i,p) means just off service i, at absolute phase p.
        // Each state may walk directly to the destination or transfer.
        std::vector<Tick> arrival(k*period,UINT64_MAX);
        Heap q;
        for (U32 i=0;i<k;++i) {
            const auto direct=tree.roads[edges[lines[i].link].to*(k+1)+k].cost;
            if (direct==UINT64_MAX) continue;
            for (U32 p=0;p<period;++p) {
                const auto state=i*period+p;
                arrival[state]=direct;
                q.emplace(direct,state);
            }
        }
        while (!q.empty()) {
            auto [dist,state]=q.top();
            q.pop();
            if (arrival[state]!=dist) continue;
            const auto next=state/period;
            const auto& line=lines[next];
            const auto pass=edges[line.link].passage;
            if (!accepts(pass,profile)) continue;
            const auto p=(state%period+period-pass.ticks%period)%period;
            const auto gap=predecessors(line,p);
            for (U32 i=0;i<k && gap;++i) {
                auto v=edges[lines[i].link].to;
                const auto walk=tree.roads[v*(k+1)+next].cost;
                if (walk==UINT64_MAX) continue;
                const auto base=dist+pass.ticks+walk;
                auto phase_id=static_cast<U32>((p+period-walk%period)%period);
                for (U32 back=0;back<gap;++back) {
                    const auto prev=i*period+phase_id;
                    if (base+back<arrival[prev]) {
                        arrival[prev]=base+back;
                        q.emplace(base+back,prev);
                    }
                    phase_id=phase_id?phase_id-1:period-1;
                }
            }
        }
        // A query now needs just one contiguous row of approach hops and
        // one phase lookup per service. No route decisions are approximated.
        tree.cost.assign(k*period,UINT64_MAX);
        for (U32 i=0;i<k;++i) {
            auto id=lines[i].link;
            if (!accepts(edges[id].passage,profile)) continue;
            for (U32 p=0;p<period;++p) {
                const auto travel=duration(id,p,0);
                const auto tail=arrival[i*period+(p+travel)%period];
                if (tail!=UINT64_MAX) tree.cost[i*period+p]=travel+tail;
            }
        }
        return tree;
    }
    Hop choose(const Profile& tree,NodeId from,Tick at) const noexcept {
        const U32 k=counters.stops,period=counters.phases;
        const auto* row=tree.roads.data()+from*(k+1);
        auto best=row[k];
        Tick walk=best.cost;
        for (U32 i=0;i<k;++i) {
            const auto d=row[i].cost;
            if (d>=best.cost) continue;
            // Unsigned at+d may wrap, so reduce at first near the horizon.
            auto p=at<=UINT64_MAX-d?(at+d)%period:(at%period+d)%period;
            auto tail=tree.cost[i*period+p];
            if (tail==UINT64_MAX) continue;
            const auto via=d?row[i].via:owner.table_.lines[i].link;
            const auto cost=d+tail;
            if (cost<best.cost || (cost==best.cost && (d<walk || (d==walk && via<best.via)))) {
                best={via,cost};
                walk=d;
            }
        }
        return best;
    }

    static U32 predecessors(const Departures& line,U32 p) {
        const auto offset=p%line.period;
        const auto& d=line.offsets;
        const auto i=std::lower_bound(d.begin(),d.end(),offset);
        if (i==d.end() || *i!=offset) return 0;
        return i==d.begin()?line.period+offset-d.back():offset-i[-1];
    }

    // Time-expanded reverse Dijkstra. At each departure, the predecessor
    // phases are exactly the interval *after* the previous departure up
    // through this one. Across a whole cycle each edge has P predecessors,
    // independent of how many departure offsets its line lists.
    Profile build(NodeId target,RouteProfile profile) const {
        const auto period=counters.phases;
        Profile tree;
        tree.cost.assign(states,UINT64_MAX);
        tree.approach.resize(states);
        tree.via.assign(states,no_link);
        Heap q;
        for (U32 p=0;p<period;++p) {
            auto state=target*period+p;
            tree.cost[state]=0;
            q.emplace(0,state);
        }
        while (!q.empty()) {
            auto [dist,state]=q.top();
            q.pop();
            if (tree.cost[state]!=dist) continue;
            for (auto id:incoming.at(state/period)) {
                const auto& e=edges[id];
                const auto& pass=e.passage;
                if (!accepts(pass,profile)) continue;
                auto p=(state%period+period-pass.ticks%period)%period;
                auto* line=get(id);
                const auto gap=line?predecessors(*line,p):1u;
                const auto walk=line?Tick{}:tree.approach[state]+pass.ticks;
                for (U32 back=0;back<gap;++back) {
                    const auto prev=e.from*period+p;
                    const auto proposed=dist+pass.ticks+back;
                    if (proposed<tree.cost[prev]) {
                        tree.cost[prev]=proposed;
                        tree.via[prev]=id;
                        tree.approach[prev]=walk;
                        q.emplace(proposed,prev);
                    } else if (proposed==tree.cost[prev] &&
                               (walk<tree.approach[prev] ||
                                (walk==tree.approach[prev] && id<tree.via[prev]))) {
                        tree.approach[prev]=walk;
                        tree.via[prev]=id;
                    }
                    p=p?p-1:period-1;
                }
            }
        }
        return tree;
    }

    Hop cached(NodeId from,NodeId target,Tick at,RouteProfile profile) {
        const Key key{target,profile};
        auto it=trees.find(key);
        if (it==trees.end()) {
            if (trees.size()==capacity) {
                auto old=std::min_element(trees.begin(),trees.end(),[](const auto& a,const auto& b){
                    return a.second.stamp<b.second.stamp;
                });
                counters.label_bytes-=old->second.bytes();
                trees.erase(old);
                ++counters.evictions;
            }
            it=trees.emplace(key,counters.stops?condensed(target,profile):build(target,profile)).first;
            counters.label_bytes+=it->second.bytes();
            ++counters.builds;
        } else ++counters.hits;
        auto& tree=it->second;
        tree.stamp=++stamp;
        if (counters.stops) return choose(tree,from,at);
        const auto i=from*counters.phases+at%counters.phases;
        return {tree.via[i],tree.cost[i]};
    }

    // On-demand working set: three searches independent of
    // the sizes of the periods. FIFO makes an earlier arrival dominant.
    // A later prefix may catch the same boat, so storing the first hop of
    // the earliest prefix would not implement the low-link-id tie break.
    // Find the optimal arrival first, then latest feasible departures
    // backwards from that deadline and finally the shortest approach.
    std::vector<Hop> prefix;
    std::vector<NodeId> visited;
    std::vector<Tick> label;
    std::vector<NodeId> touched;
    void begin(NodeId start,Heap& q) {
        if (label.empty()) label.resize(nodes,UINT64_MAX);
        for (auto i:touched) label[i]=UINT64_MAX;
        touched.clear();
        touched.push_back(start);
        label[start]=0;
        q.emplace(0,start);
    }
    void relax(NodeId node,Tick cost,Heap& q) {
        if (cost>=label[node]) return;
        if (label[node]==UINT64_MAX) touched.push_back(node);
        label[node]=cost;
        q.emplace(cost,node);
    }
    Tick duration(LinkId id,Tick at,Tick elapsed) const {
        const auto* line=get(id);
        return edges[id].passage.ticks+(line?wait_for(*line,at,elapsed):Tick{});
    }
    Tick arrival(NodeId from,NodeId target,Tick at,RouteProfile profile) {
        Heap q;
        begin(from,q);
        while (!q.empty()) {
            auto [dist,v]=q.top();
            q.pop();
            if (label[v]!=dist) continue;
            if (v==target) return dist;
            for (auto id:outgoing.at(v)) {
                const auto& e=edges[id];
                if (!accepts(e.passage,profile)) continue;
                const auto travel=duration(id,at,dist);
                if (travel<UINT64_MAX-dist) relax(e.to,dist+travel,q);
            }
        }
        return UINT64_MAX;
    }
    Hop search(NodeId from,NodeId target,Tick at,RouteProfile profile) {
        ++counters.searches;
        auto eta=arrival(from,target,at,profile);
        if (eta==UINT64_MAX) return {};
        Heap q;
        begin(target,q);
        while (!q.empty()) {
            auto [back,v]=q.top();
            q.pop();
            if (label[v]!=back || back==eta) continue;
            for (auto id:incoming.at(v)) {
                const auto& e=edges[id];
                if (!accepts(e.passage,profile) || e.passage.ticks>eta-back) continue;
                const auto bound=eta-back-e.passage.ticks;
                const auto* line=get(id);
                const auto earlier=line?rewind_by(*line,at,bound):0;
                if (earlier<=bound) relax(e.from,eta-bound+earlier,q);
            }
        }
        // On the set of prefixes meeting that deadline, minimize the
        // time spent on ordinary roads before the first service or goal.
        // This excludes pointless cycles on the way to the same boat.
        if (prefix.empty()) prefix.resize(nodes);
        for (auto v:visited) prefix[v]=Hop{};
        visited.clear();
        visited.push_back(from);
        prefix[from]={no_link,0};
        q.emplace(0,from);
        Tick best=UINT64_MAX;
        LinkId first=no_link;
        while (!q.empty()) {
            auto [walk,v]=q.top();
            q.pop();
            if (walk>best) break;
            if (prefix[v].cost!=walk) continue;
            const auto via=prefix[v].via;
            if (v==target) {
                first=std::min(first,via);
                best=walk;
                continue;
            }
            for (auto id:outgoing.at(v)) {
                const auto& e=edges[id];
                if (!accepts(e.passage,profile) || label[e.to]>=eta-walk ||
                    duration(id,at,walk)>eta-walk-label[e.to]) continue;
                const auto edge=walk?via:id;
                if (get(id)) {
                    first=std::min(first,edge);
                    best=walk;
                    continue;
                }
                const auto cost=walk+e.passage.ticks;
                auto& next=prefix[e.to];
                if (cost<next.cost) {
                    if (!next.reachable()) visited.push_back(e.to);
                    next={edge,cost};
                    q.emplace(cost,e.to);
                } else if (cost==next.cost) next.via=std::min(next.via,edge);
            }
        }
        if (first!=no_link) return {first,eta};
        throw std::logic_error("inconsistent latest departure");
    }
};

ScheduledRoutes::ScheduledRoutes(const Routes& graph,Timetable data,U32 cache_limit)
    :table_(std::move(data)),index_(graph.links().size(),no_link) {
    if (!table_.valid(index_.size())) throw std::invalid_argument("invalid timetable");
    for (U32 i=0;i<table_.lines.size();++i) index_[table_.lines[i].link]=i;
    if (timed()) search_=std::make_unique<Search>(*this,graph,cache_limit);
}
ScheduledRoutes::~ScheduledRoutes()=default;
ServiceStats ScheduledRoutes::stats() const noexcept {
    return search_?search_->counters:ServiceStats{};
}
bool ScheduledRoutes::open(LinkId id,Tick now) const noexcept {
    const auto i=index_[id];
    if (i==no_link) return true;
    const auto& line=table_.lines[i];
    return std::binary_search(line.offsets.begin(),line.offsets.end(),static_cast<U32>(now%line.period));
}
std::optional<Tick> ScheduledRoutes::slot(LinkId id,Tick now,std::size_t skip) const noexcept {
    const auto i=index_[id];
    if (i==no_link) {
        if (skip>UINT64_MAX-now) return std::nullopt;
        return now+skip;
    }
    const auto& line=table_.lines[i];
    const auto& d=line.offsets;
    const auto offset=static_cast<U32>(now%line.period);
    const auto first=static_cast<U64>(std::lower_bound(d.begin(),d.end(),offset)-d.begin());
    // Advance by whole cycles plus a bounded remainder, with no loop over
    // missed sailings and no wrapping at the end of the simulation clock.
    const auto local=first+skip%d.size();
    const auto base=now-offset;
    auto cycles=skip/d.size();
    if (local>=d.size()) {
        if (cycles==UINT64_MAX) return std::nullopt;
        ++cycles;
    }
    if (cycles>(UINT64_MAX-base)/line.period) return std::nullopt;
    const auto start=base+cycles*line.period;
    const auto delta=d[local%d.size()];
    if (delta>UINT64_MAX-start) return std::nullopt;
    return start+delta;
}
Hop ScheduledRoutes::plan(NodeId from,NodeId to,Tick at,RouteProfile profile) {
    if (!profile.units) throw std::invalid_argument("zero capacity request");
    if (from>=search_->nodes || to>=search_->nodes) throw std::out_of_range("route endpoint");
    if (from==to) return {no_link,0};
    if (search_->capacity) return search_->cached(from,to,at,profile);
    return search_->search(from,to,at,profile);
}
void ScheduledRoutes::invalidate(const Routes& graph) noexcept {
    if (search_) {
        search_->edges=graph.links();
        search_->trees.clear();
        search_->counters.label_bytes=0;
    }
}

} // namespace detail
} // namespace meridian
