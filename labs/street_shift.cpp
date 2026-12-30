#include "street_day.hpp"
#include "street_tables.hpp"
#include <iomanip>
#include <iostream>

namespace {
using namespace lab;
using namespace lab::city;
void run(const Streets& roads,U32 people,bool close,U32 reload,U32 mode) {
    Stopwatch init;
    StreetDay day(roads,people,close,mode?1u:0u);
    if (mode>=2) {
        Executor workers(4);
        StreetTables tables(roads,workers,mode==3);
        tables.apply(day.transit);
        tables.report();
    }
    const auto setup=init.ms();
    const auto& graph=day.transit.network();
    const auto s=graph.stats();
    std::cout<<std::fixed<<std::setprecision(6)<<"riders="<<people<<" disrupted="<<close
        <<" solver="<<mode<<" checkpoint="<<reload<<" content="<<day.content<<" roster="<<day.roster
        <<" setup_ms="<<setup<<" index_ms="<<day.index_ms<<" profile_slots="<<s.label_capacity
        <<" hub_records="<<s.hub_entries<<" hub_bytes="<<s.hub_bytes<<std::endl;
    Samples ticks,returning,leaving,edits;
    std::size_t peak=0,waiting=0;
    U64 active_ticks=0,over=0,queued_sum=0;
    U64 solves=0,queries=0,evictions=0,table_hits=0;
    std::string bytes;
    U32 loaded=0;
    auto record=[&] {
        auto stat=day.transit.network().stats();
        solves+=stat.shortcut_queries;
        queries+=stat.hub_queries;
        table_hits+=stat.direction_queries;
        evictions+=stat.profile_evictions;
    };
    for (U32 t=0;t<day.duration;++t) {
        if (t==reload && t) {
            Stopwatch save;
            bytes=day.save();
            auto save_ms=save.ms();
            auto before=day.digest();
            auto counts=day.stats;
            record();
            auto active=day.transit.counts().total();
            Stopwatch load;
            day.load(bytes);
            auto load_ms=load.ms();
            require(day.digest()==before && day.stats==counts && day.now()==t &&
                    day.transit.counts().total()==active && bytes==day.save(),"noncanonical street load");
            ++loaded;
            std::cout<<"checkpoint_bytes="<<bytes.size()<<" active_on_disk="<<active
                <<" save_ms="<<save_ms<<" load_ms="<<load_ms<<" canonical=1"<<std::endl;
        }
        Stopwatch watch;
        day.step();
        const auto cost=watch.ms();
        const auto count=day.transit.counts();
        ticks.add(cost);
        if (count.total()) {
            ++active_ticks;
            (t<day.return_at?leaving:returning).add(cost);
        }
        if (close && (t==day.close_at || t==day.reopen_at)) edits.add(cost);
        peak=std::max(peak,count.total());
        waiting=std::max(waiting,count.queued);
        queued_sum+=count.queued;
        over+=cost>12.5;
        if (t==699) {
            const auto line=[&](U32 k) {return day.transit.queue_size(roads.bridge[k]);};
            std::cout<<"policy_tick="<<day.now()<<" closed="<<day.closed()<<" sent_at_sample="<<day.stats[0].sent
                <<" arrived_at_sample="<<day.stats[0].arrived<<" moving_at_sample="<<count.moving
                <<" queued_at_sample="<<count.queued<<" main_line="<<line(0)+line(1)
                <<" north_line="<<line(2)+line(3)<<std::endl;
        }
        if (t==day.return_at-1) {
            std::cout<<"at_work="<<day.stats[0].arrived<<" last_arrival="<<day.stats[0].last<<std::endl;
        }
    }
    record();
    ticks.print("street_all");
    leaving.print("street_outbound_active");
    returning.print("street_inbound_active");
    edits.print("street_bridge_change");
    for (U32 phase=0;phase<2;++phase) {
        const auto& r=day.stats[phase];
        std::cout<<"leg="<<phase<<" sent="<<r.sent<<" arrived="<<r.arrived<<" latest="<<r.last
            <<" main="<<r.via_main<<" north="<<r.via_north<<" elapsed="<<r.elapsed
            <<" wait="<<r.waits<<" hops="<<r.hops<<'\n';
    }
    require(day.complete() && !day.transit.counts().total(),"not everyone got home");
    require(queued_sum==day.stats[0].waits+day.stats[1].waits,"unaccounted waiting time");
    require(!mode || ((queries || table_hits) && !evictions),"route index lost");
    require(mode<2 || table_hits || people<10,"unused direction table");
    std::cout<<"peak_travelers="<<peak<<" peak_queue="<<waiting<<" active_ticks="<<active_ticks
        <<" over_12.5_ms="<<over<<" queries="<<solves<<" shared_queries="<<queries
        <<" evictions="<<evictions<<" table_queries="<<table_hits<<" loads="<<loaded<<" digest="<<day.digest()
        <<" queued_tick_sum="<<queued_sum<<" all_home=1\n";
    memory();
    std::cout<<"result=PASS\n";
}
} // namespace
int main(int argc,char** argv) try {
    const auto people=argc>1?number(argv[1],1,100'000):100'000u;
    const auto close=argc>2?number(argv[2],0,1):1u;
    const auto reload=argc>3?number(argv[3],0,StreetDay::duration-1):511u;
    const auto mode=argc>4?number(argv[4],0,3):1u;
    const auto narrow=argc>5?number(argv[5],0,1):1u;
    Stopwatch timer;
    District city0;
    const auto layout=timer.ms();
    timer={};
    Streets roads(city0.view,narrow?Streets::Width::narrow:Streets::Width::regular);
    std::cout<<"streets layout_ms="<<layout<<" graph_ms="<<timer.ms()<<" grid="<<side<<'x'<<side
             <<" plots="<<city0.view.coverage().plots<<" layout="<<city0.places.digest<<'\n';
    roads.report();
    run(roads,people,close!=0,reload,mode);
} catch(const std::exception& e) {
    std::cerr<<"street_shift: "<<e.what()<<'\n';
    return 1;
}
