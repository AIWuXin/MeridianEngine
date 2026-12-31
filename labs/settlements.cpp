#include "settlements.hpp"
#include "basins.hpp"
#include "ss_clock.hpp"
#include "ss_options.hpp"
#include "locality.hpp"
#include <iomanip>

int main(int argc,char** argv) try {
    using namespace lab;
    using namespace lab::daily;
    const U32 n=argc>1?number(argv[1],1,30'000):600;
    const U32 share=argc>2?number(argv[2],4,100):40;
    const U32 lanes=argc>3?number(argv[3],1,32):4;
    const U32 days=argc>4?number(argv[4],1,BridgePlan::max_days):1;
    const bool dense=argc>5 && number(argv[5],0,1);
    const U32 stagger=argc>6?number(argv[6],0,half):0;
    const bool compact=argc>7?number(argv[7],0,1)!=0:!dense;
    const bool weighted=argc>8 && number(argv[8],0,1);
    const U32 grain=argc>9?number(argv[9],1,65536):12;
    const U32 profile_costs=argc>10?number(argv[10],0,2):0;
    const Methods methods{grain,argc>11?number(argv[11],0,Methods::supported):dense?0u:Methods::defaults};
    require(argc<=12 && !(compact && dense) && (!weighted || (n==30000 && share==40)),
        "usage: settlements places share lanes days eager stagger compact basins [grain profile flags]");
    std::cout<<"mode=settlements rows="<<n*1000<<" places="<<n<<" share="<<share
             <<" lanes="<<lanes<<" days="<<days<<" dense="<<dense<<" stagger="<<stagger
             <<" compact="<<compact<<" basins="<<weighted<<" profile="<<profile_costs;
    methods.print();
    std::cout<<" warmup=0"<<std::endl;
    Executor pool(lanes);
    Stopwatch prepare;
    DistrictBands profile{n*1000,n,weighted?4u:0u,share,stagger};
    if (weighted) profile=basin_bands(profile);
    Settlements towns(profile,dense,compact);
    methods.apply(towns);
    TownProfile stats;
    std::unique_ptr<Locality> model;
    std::vector<proof::Wake> wakes;
    if (profile_costs==2) model=std::make_unique<Locality>();
    std::cout<<"prepare_ms="<<prepare.ms()<<'\n';
    memory();
    Samples samples;
    const Tick steps=Tick{days}*Population::period;
    const bool segmented=days>360;
    samples.data.reserve((segmented?30:days)*Population::period);
    U64 peak_wakes=0,peak_deliveries=0;
    bench::Timeline run;
    for (Tick i=0;i<steps;++i) {
        const auto from=towns.visited(),before=towns.totals().arrived;
        Stopwatch step;
        towns.step(pool,model?&wakes:nullptr,false,profile_costs?&stats:nullptr);
        auto t=step.ms();
        if (model) towns.trace_arrays(*model,wakes);
        samples.add(t);
        run.add(t);
        if ((i+1)%(30*Population::period)==0 || i+1==steps) {
            run.cut((i+1)/Population::period);
            if (n==1 && days==96'000 && (i+1)%(Tick{3000}*Population::period)==0) {
                const auto& checkpoint=towns.totals();
                std::cout<<"local_boundary="<<i+1<<" sent="<<checkpoint.sent<<" arrived="<<checkpoint.arrived
                         <<" active="<<towns.active().total()<<" hops="<<checkpoint.hops<<" changes="<<checkpoint.changes
                         <<" receipt="<<checkpoint.digest<<" history="<<towns.audit()<<'\n';
            }
            if (segmented) {
                samples.print("segment_ticks");
                samples.data.clear();
            }
        }
        peak_wakes=std::max(peak_wakes,towns.visited()-from);
        peak_deliveries=std::max(peak_deliveries,towns.totals().arrived-before);
    }
    std::cout<<"loop_ms="<<run.last<<" peak_wakes="<<peak_wakes
             <<" peak_deliveries="<<peak_deliveries<<'\n';
    samples.print("all_ticks");
    towns.report();
    if (profile_costs) stats.print();
    if (model) model->print();
    const auto& totals=towns.totals();
    const auto hot=2*towns.visited()*sizeof(Work)+(totals.sent+2*totals.arrived)*sizeof(U64);
    std::cout<<"records_results_bytes="<<hot<<" useful_gib_s="
             <<(static_cast<double>(hot)*1000./run.last/(1ULL<<30))<<'\n';
    Stopwatch check;
    const auto digest=towns.audit();
    auto full=towns.finish_open_waves();
    std::cout<<"tail_pending="<<(full.sent-towns.totals().sent)<<" tail_on_road="<<towns.active().total()
             <<" with_tail_delivered="<<full.arrived<<" with_tail_digest="<<full.digest<<'\n';
    require(towns.agents()==U64{n}*10*share-profile.large*Crossing::requests &&
            full.arrived==2*days*towns.agents(),
        "wrong number of participating residents");
    memory();
    std::cout<<"audit_ms="<<check.ms()<<" digest="<<digest<<'\n';
    run.print();
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
