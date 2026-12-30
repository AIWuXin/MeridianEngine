#include "survey.hpp"

namespace {
using namespace lab;
using namespace lab::survey;

U64 exercise(const Atlas& atlas,const Report& report,U32 count,bool cycle) {
    Trial sim(atlas,report,0,count);
    const auto& first=report.paths[0];
    const auto& high_water=report.paths[2];
    require(first.found() && high_water.found() && first.stops.size()==2 &&
        high_water.cost>first.cost && first.cost>12,"unexpected detour");
    std::vector<Tick> first_hop(count,UINT64_MAX);
    std::vector<Journey> before,after;
    std::vector<std::uint8_t> seen(count);
    Samples costs,switches;
    U64 old_occupants=0,low_arrivals=0,detours=0,first_done=UINT64_MAX;
    auto change=[&](U32 stage) {
        sim.traffic().copy_journeys(before);
        const auto same=sim.level()==stage;
        const auto prior=sim.switches;
        Stopwatch timer;
        sim.change(stage);
        const auto elapsed=timer.ms();
        sim.traffic().copy_journeys(after);
        if (same) {
            require(before==after && sim.switches==prior,"redundant level changed trips");
            return;
        }
        require(sim.switches==prior+1 && sim.level()==stage,"did not change level");
        switches.add(elapsed);
        require(before.size()==after.size(),"lost crossing on update");
        for (std::size_t i=0;i<before.size();++i) {
            auto old=before[i],now=after[i];
            if (old.stage==Stage::moving) {
                require(old==now,"modified admitted trip");
                const auto& entry=atlas.catalog().entries()[now.link/2];
                old_occupants+=!entry.available(stage);
                const auto& link=atlas.network(stage)[now.link];
                require(atlas.position(now.link,0.)==atlas.center(link.from) &&
                        atlas.position(now.link,1.)==atlas.center(link.to),"retired geometry missing");
            } else {
                old.link=no_link;
                old.stage=Stage::pending;
                require(old==now,"lost wait age on exchange");
            }
        }
    };
    while (!sim.complete()) {
        const auto t=sim.traffic().now();
        if (t==12) { change(2); change(2); }
        if (cycle && t>12 && t<count/4 && t%31==8)
            change(static_cast<U32>((sim.level()+1)%3));
        if (cycle && t==count/4+30) change(0);
        Stopwatch tick;
        auto done=sim.step();
        costs.add(tick.ms());
        for (auto a:sim.admissions()) {
            require(atlas.catalog().entries()[a.link/2].available(sim.level()),"submerged admission");
            if (first_hop[a.id]==UINT64_MAX) first_hop[a.id]=a.entered;
        }
        for (auto a:done) {
            require(!seen.at(a.id)++ && a.finish==t && first_hop[a.id]!=UINT64_MAX,"arrival identity");
            first_done=std::min(first_done,t);
            if (first_hop[a.id]<12) {
                ++low_arrivals;
                require(a.hops==1 && t==first_hop[a.id]+first.cost,"old path altered");
            } else if (!cycle) {
                ++detours;
                require(a.hops==high_water.stops.size()-1 &&
                    t==first_hop[a.id]+high_water.cost,"wrong distance after tide");
            }
        }
        require(t<count+2000,"tide experiment did not drain");
    }
    require(old_occupants>=48 && low_arrivals==48 && (cycle || detours==count-48),"incorrect split");
    require(sim.dispatched==count && sim.delivered==count &&
            std::ranges::all_of(seen,[](auto n){return n==1;}),"lost delivery");
    std::cout<<"changing_tide repeated="<<cycle<<" trips="<<count<<" dispatch="<<sim.dispatched
             <<" delivered="<<sim.delivered<<" hops="<<sim.hops<<" first_arrival="<<first_done
             <<" end="<<sim.traffic().now()<<" changes="<<sim.switches
             <<" using_retired_at_switch="<<old_occupants<<" early_admissions="<<low_arrivals
             <<" later_admissions="<<count-low_arrivals<<" build_ms="<<sim.prepare_ms
             <<" prewarm_ms="<<sim.warm_ms<<" digest="<<sim.digest<<'\n';
    switches.print("exchange"); costs.print("ticks_including_ledger");
    return sim.digest;
}
} // namespace
int main(int argc,char** argv) try {
    const auto count=argc>1?number(argv[1],128,40'000):512;
    Stopwatch build;
    Atlas atlas;
    auto pair=atlas.example();
    auto sample=atlas.route(pair);
    const auto& catalog=atlas.catalog();
    std::size_t sum=0;
    for (U32 i=0;i<catalog.layers();++i) sum+=catalog.ids(i).size();
    std::cout<<"tides stops="<<towns<<" layers="<<catalog.layers()<<" locals="<<sum
             <<" unique="<<catalog.entries().size()<<" bytes="<<catalog.storage_bytes()
             <<" atlas_ms="<<build.ms()<<" source="<<pair.a<<" target="<<pair.b
             <<" low_cost="<<sample.paths[0].cost<<" high_cost="<<sample.paths[2].cost
             <<" high_stops="<<sample.paths[2].stops.size()<<std::endl;
    auto stable=exercise(atlas,sample,count,false);
    auto repeated=exercise(atlas,sample,count,true);
    require(stable==exercise(atlas,sample,count,false),"non-reproducible tide transport");
    require(repeated==exercise(atlas,sample,count,true),"non-reproducible repeat transport");
    memory();
    std::cout<<"result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
