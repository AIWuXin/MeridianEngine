#include "overland.hpp"
#include <map>

namespace {
using namespace lab;
using namespace lab::overland;

// Symmetric adjacency table owned by the host. Updating both ends makes
// removal of a deleted terminal independent of the new geometry.
struct Registry {
    const Terrain& t;
    std::vector<std::map<CellIndex,Corridor>> outgoing;
    Links patch;
    Registry(const Terrain& terrain,const Links& links)
        :t(terrain),outgoing(terrain.sites.size()) { insert(links); }
    void insert(const Links& links) {
        for (const auto& c:links) {
            outgoing[t.node[c.a]][c.b]=c;
            outgoing[t.node[c.b]][c.a]=c;
        }
    }
    void refresh() {
        t.network->affected_corridors(patch);
        for (auto root:t.network->changed_terminals()) {
            auto& links=outgoing[t.node[root]];
            for (const auto& [key,edge]:links) {
                static_cast<void>(edge);
                outgoing[t.node[key]].erase(root);
            }
            links.clear();
        }
        insert(patch);
    }
    void verify(const Links& graph) const {
        std::size_t index=0;
        for (std::size_t n=0;n<outgoing.size();++n) {
            const auto a=t.sites[n];
            for (const auto& [b,e]:outgoing[n]) {
                require(outgoing[t.node[b]].at(a)==e,"asymmetric corridor");
                if (a<b) {
                    require(index<graph.size() && graph[index]==e,"incremental graph divergence");
                    ++index;
                }
            }
        }
        require(index==graph.size(),"missing incremental graph links");
    }
};

void drive(const Terrain& t,const Links& edges) {
    const auto n=static_cast<U32>(t.sites.size());
    auto links=t.graph(edges);
    Ids root(n),size(n,1);
    std::iota(root.begin(),root.end(),0);
    auto top=[&](NodeId i) {
        while (root[i]!=i) {
            root[i]=root[root[i]];
            i=root[i];
        }
        return i;
    };
    for (auto& e:links) {
        auto a=top(e.from),b=top(e.to);
        if (a==b) continue;
        if (size[a]<size[b]) std::swap(a,b);
        size[a]+=size[b];
        root[b]=a;
    }
    const auto biggest=static_cast<NodeId>(std::max_element(size.begin(),size.end())-size.begin());
    Ids origins;
    for (NodeId i=0;i<n;++i) if (top(i)==biggest) origins.push_back(i);
    require(origins.size()>1,"no traversable component");
    const auto count=static_cast<U32>(origins.size());
    auto destination=origins[count/2];
    Routes check(n,links,4);
    Transit transit(n,std::move(links),4);
    Ids route;
    U64 required=0,longest=0,tiles=0;
    Stopwatch launch;
    for (auto origin:origins) {
        if (origin==destination) continue;
        auto hop=check.next(origin,destination);
        require(hop.reachable() && transit.submit({origin,origin,destination}),
                "disconnected corridor network");
        required+=hop.cost;
        if (hop.cost>longest || origin%97==0) {
            require(t.path(check,edges,origin,destination,route),"missing physical trace");
            tiles+=route.size();
            longest=std::max(longest,hop.cost);
        }
    }
    const auto submit_ms=launch.ms();
    U64 arrived=0,travelling=0,queued=0,hops=0;
    Samples timing;
    while (transit.counts().total()) {
        Stopwatch work;
        auto done=transit.step();
        timing.add(work.ms());
        for (auto& a:done) {
            travelling+=a.finish-a.start-a.waited;
            queued+=a.waited;
            hops+=a.hops;
        }
        arrived+=done.size();
        require(transit.now()<1000000,"overland gridlock");
    }
    require(travelling==required && arrived+1==count,"overland timing mismatch");
    std::cout<<"largest_component="<<count<<" journeys="<<arrived<<" submitted_ms="<<submit_ms
             <<" checked_route_samples="<<tiles<<" longest_cost="<<longest<<" hops="<<hops
             <<" summed_moving_ticks="<<travelling<<" summed_wait="<<queued
             <<" completed_at="<<transit.now()<<'\n';
    timing.print("overland_traffic");
}

void run(std::uint8_t level,U32 sites,U32 lanes,bool verify) {
    Terrain t(level,sites,lanes);
    std::cout<<"overland level="<<unsigned(level)<<" samples="<<t.grid.size()
             <<" sites="<<t.sites.size()<<" seed="<<seed<<" lanes="<<lanes
             <<" generation_ms="<<t.generation_ms<<" flood_ms="<<t.flood_ms
             <<" choose_ms="<<t.prepare_ms<<" access_ms="<<t.access_ms
             <<" access_bytes="<<t.network->storage_bytes()<<" water_bytes="<<t.ocean->storage_bytes()<<'\n';
    Links links,initial;
    auto inspect=[&](std::size_t edits,double repair,bool confirm) {
        auto stats=t.network->stats();
        Stopwatch timer;
        t.network->corridors(links);
        const auto extract=timer.ms();
        std::cout<<"surface_dm="<<t.surface<<" edits="<<edits<<" repair_ms="<<repair
                 <<" invalidated="<<stats.invalidated<<" affected="<<t.network->affected().size()
                 <<" expanded="<<stats.expanded<<" peak_frontier="<<stats.peak_frontier
                 <<" corridors="<<links.size()<<" edges_full_scan_ms="<<extract;
        const auto signature=audit(t,links);
        std::cout<<" links_signature="<<signature;
        if (verify && confirm) {
            Stopwatch check;
            t.compare_full();
            std::cout<<" cold_check_ms="<<check.ms()<<" cold_equal=1";
        }
        std::cout<<std::endl;
    };
    inspect(0,0,false);
    initial=links;
    Registry registry(t,initial);
    for (auto level_dm:{high,low}) {
        Stopwatch change;
        const auto n=t.adjust(level_dm);
        const auto ms=change.ms();
        Stopwatch patch;
        registry.refresh();
        const auto patch_ms=patch.ms();
        inspect(n,ms,true);
        registry.verify(links);
        std::cout<<"changed_terminals="<<t.network->changed_terminals().size()
                 <<" patch_links="<<registry.patch.size()<<" patch_ms="<<patch_ms
                 <<" incremental_equal=1\n";
    }
    require(links==initial,"changed graph after restoring water");
    Samples micro,total,patching;
    U64 edited=0,touched=0;
    for (int day=0;day<360;++day) {
        Stopwatch step;
        edited+=t.adjust(t.surface+(day<180?1:-1));
        const auto cost=step.ms();
        registry.refresh();
        const auto elapsed=step.ms();
        micro.add(cost);
        total.add(elapsed);
        patching.add(elapsed-cost);
        if (verify && (day==62 || day==179 || day==272)) {
            t.network->corridors(links);
            registry.verify(links);
        }
        touched+=t.network->affected().size();
    }
    t.network->corridors(links);
    require(links==initial && t.surface==low,"changed graph after fine cycle");
    registry.verify(links);
    if (verify) t.compare_full();
    std::cout<<"fine_changes="<<edited<<" affected_samples="<<touched<<" cycle_equal=1\n";
    micro.print("shoreline_access_repair");
    patching.print("shoreline_patch_graph");
    total.print("shoreline_access_and_graph");
    drive(t,links);
    memory();
}
} // namespace
int main(int argc,char** argv) try {
    run(static_cast<std::uint8_t>(argc>1?number(argv[1],7,10):9),
        argc>2?number(argv[2],10,100000):30000,argc>3?number(argv[3],1,16):4,
        argc<=4 || number(argv[4],0,1));
    std::cout<<"result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
