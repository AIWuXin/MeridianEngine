#include "world_links.hpp"
#include <array>

using namespace lab;
using namespace lab::geo;

int main(int argc,char** argv) try {
    const auto trips=argc>1?number(argv[1],1,50000):12000;
    Executor pool(4);
    Atlas atlas(pool);
    atlas.report();
    Transit sim(count,atlas.links,8);
    Stopwatch init;
    const std::array<LinkId,2> frequent{0,1};
    const bool ready=sim.prepare_routes(UINT32_MAX,frequent);
    const auto setup=init.ms();
    auto stats=sim.network().stats();
    std::cout<<"shortcut_ready="<<ready<<" setup_ms="<<setup<<" fill="<<stats.shortcut_arcs
             <<" core="<<stats.indexed_nodes<<" labels_max="<<stats.label_capacity
             <<" triangles="<<stats.triangles<<std::endl;
    require(ready,"geographical shortcuts exceed budget");
    const auto& centers=district_sites().centers;
    for (U32 i=0;i<atlas.links.size();++i) {
        const auto& link=atlas.links[i];
        require(atlas.point(i,0)==centers[link.from] &&
                atlas.point(i,1)==centers[link.to],"geographical endpoint mismatch");
        auto middle=atlas.point(i,.37);
        require(length(middle-atlas.point(i^1u,.63))<1.e-10 &&
            std::abs(length(middle)-1.)<1.e-12,"segment reversal drift");
    }
    U64 sent=0,delivered=0,peak=0,hops=0,latest=0,wait=0,signature=0;
    Samples timing;
    while (sent<trips || sim.counts().total()) {
        Stopwatch step;
        const auto tick=sim.now();
        if (tick==2800 || tick==4200) for (auto id:frequent) {
            auto p=atlas.links[id].passage;
            if (tick==2800) p.capacity=0;
            sim.change(id,p);
        }
        if (tick%8==0) for (U32 j=0;j<16 && sent<trips;++j) {
            auto from=static_cast<U32>(sent%count);
            auto to=static_cast<U32>(draw(132,from,tick/8,j)%count);
            if (from==to) to=(to+1)%count;
            require(sim.submit({++sent,from,to}),"failed launch");
        }
        for (auto a:sim.step()) {
            ++delivered;
            latest=std::max(latest,a.finish-a.start);
            wait+=a.waited;
            hops+=a.hops;
            signature=mix64(signature+mix64(a.id)+a.finish);
        }
        timing.add(step.ms());
        const auto state=sim.counts();
        peak=std::max<U64>(peak,state.total());
        require(!state.blocked && tick<100000,"blocked");
    }
    require(delivered==trips,"wrong arrival count");
    stats=sim.network().stats();
    std::cout<<"trips="<<sent<<" arrived="<<delivered<<" peak_in_transit="<<peak
             <<" longest="<<latest<<" wait="<<wait<<" hops="<<hops
             <<" customizations="<<stats.customizations<<" overlay="<<stats.overlay_refreshes
             <<" evictions="<<stats.profile_evictions<<" labels="<<stats.label_updates
             <<" signature="<<signature<<'\n';
    timing.print("geographical_transport");
    memory();
    std::cout<<"result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
