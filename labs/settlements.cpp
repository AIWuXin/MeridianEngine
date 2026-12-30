#include "settlements.hpp"
#include "basins.hpp"
#include <iomanip>

int main(int argc,char** argv) try {
    using namespace lab;
    using namespace lab::daily;
    const U32 n=argc>1?number(argv[1],1,30'000):600;
    const U32 share=argc>2?number(argv[2],4,100):40;
    const U32 lanes=argc>3?number(argv[3],1,32):4;
    const U32 days=argc>4?number(argv[4],1,360):1;
    const bool dense=argc>5 && number(argv[5],0,1);
    const U32 stagger=argc>6?number(argv[6],0,half):0;
    const bool compact=argc>7?number(argv[7],0,1)!=0:!dense;
    const bool weighted=argc>8 && number(argv[8],0,1);
    require(argc<=9 && !(compact && dense) && (!weighted || (n==30000 && share==40)),
        "usage: settlements places share lanes days eager stagger compact basins");
    std::cout<<"mode=settlements rows="<<n*1000<<" places="<<n<<" share="<<share
             <<" lanes="<<lanes<<" days="<<days<<" dense="<<dense<<" stagger="<<stagger
             <<" compact="<<compact<<" basins="<<weighted<<" warmup=0"<<std::endl;
    Executor pool(lanes);
    Stopwatch prepare;
    DistrictBands profile{n*1000,n,weighted?4u:0u,share,stagger};
    if (weighted) profile=basin_bands(profile);
    Settlements towns(profile,dense,compact);
    std::cout<<"prepare_ms="<<prepare.ms()<<'\n';
    memory();
    Samples samples;
    samples.data.reserve(days*Population::period);
    U64 peak_wakes=0,peak_deliveries=0;
    U32 over=0,late=0;
    double tail=0,peak_tail=0;
    Stopwatch run;
    for (U32 i=0;i<days*Population::period;++i) {
        const auto from=towns.visited(),before=towns.totals().arrived;
        Stopwatch step;
        towns.step(pool);
        auto t=step.ms();
        samples.add(t);
        over+=t>12.5;
        tail=std::max(0.,tail+t-12.5);
        late+=tail>0;
        peak_tail=std::max(peak_tail,tail);
        peak_wakes=std::max(peak_wakes,towns.visited()-from);
        peak_deliveries=std::max(peak_deliveries,towns.totals().arrived-before);
    }
    std::cout<<"loop_ms="<<run.ms()<<" peak_wakes="<<peak_wakes
             <<" peak_deliveries="<<peak_deliveries<<'\n';
    samples.print("all_ticks");
    towns.report();
    Stopwatch check;
    const auto digest=towns.audit();
    auto full=towns.finish_open_waves();
    std::cout<<"tail_pending="<<(full.sent-towns.totals().sent)<<" tail_on_road="<<towns.active().total()
             <<" with_tail_delivered="<<full.arrived<<" with_tail_digest="<<full.digest<<'\n';
    require(towns.agents()==U64{n}*10*share-profile.large*Crossing::requests &&
            full.arrived==2*days*towns.agents(),
        "wrong number of participating residents");
    memory();
    std::cout<<"audit_ms="<<check.ms()<<" digest="<<digest<<" over_12.5_ms="<<over
             <<" late_completions="<<late<<" peak_synthetic_backlog_ms="<<peak_tail
             <<" final_synthetic_backlog_ms="<<tail<<" result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
