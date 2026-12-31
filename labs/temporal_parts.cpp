// Independent timing fixtures. There is no Year throughput in this file.
#include "ss_options.hpp"
#include "ss_clock.hpp"

namespace {
using namespace lab;
struct Trial {
    U64 digest{},events{},visits{},batches{},objects{};
    bool operator==(const Trial&) const=default;
};
void result(U32 run,U32 method,const Trial& trial,double wall,double cpu,U64 cycles) {
    std::cout<<std::fixed<<std::setprecision(6)
             <<"run="<<run<<" method="<<method<<" wall_ms="<<wall<<" cpu_ms="<<cpu
             <<" thread_work="<<cycles<<" unit="<<ThreadWork::unit<<" digest="<<trial.digest
             <<" releases="<<trial.events<<" visits="<<trial.visits<<" batches="<<trial.batches
             <<" objects="<<trial.objects<<std::endl;
}
Trial cities(U32 type,U32 days,U32 method,U32 run) {
    auto c=type==1?city::Capital::reference()->create():Crossing{43};
    Shipments goods;
    if (method&1) c.prepare_alternative();
    c.transport.prefer_batched_directions((method&64)!=0);
    if (method&2) c.transport.prefer_shared_decisions(true);
    if (method&4) c.transport.prefer_ordered_queues(true);
    using Packing=Transit::MovePacking;
    if (method&24) c.transport.prefer_packed_moves((method&16)?
        ((method&32)?Packing::combine:Packing::converge):Packing::departures);
    Trial t;
    const auto cpu=bench::cpu_ms();
    const auto start=ThreadWork::sample();
    Stopwatch watch;
    for (U32 d=0;d<days;++d) {
        if (d) c.edit(false);
        for (Tick i=0;i<Crossing::cycle;++i) {
            if (i==Crossing::close_at) c.edit(true);
            const auto from=c.sent;
            auto receipts=c.step(false);
            goods.step(c,from,receipts);
        }
        require(c.sent==c.delivered && c.sent==Crossing::requests && !c.transport.counts().total() &&
                (!c.back || c.back->arrived==c.sent),"missing city trip");
    }
    const auto ms=watch.ms();
    const auto work=ThreadWork::since(start);
    const auto used=bench::cpu_ms()-cpu;
    t.visits=Tick{days}*Crossing::cycle;
    t.batches=t.visits;
    t.objects=Tick{days}*Crossing::requests*(c.back?2u:1u);
    t.events=c.hops+(c.back?c.back->hops:0);
    t.digest=mix64(c.digest+c.wait_total+goods.audit()+(c.back?c.back->digest+c.back->wait:0));
    std::cout<<"avoided_queries="<<c.transport.shared_decisions()<<" ordered_releases="<<c.transport.ordered_releases()<<" packed_moves="<<c.transport.packed_moves()
             <<" batched_directions="<<c.transport.batched_directions()<<'\n';
    result(run,method,t,ms,used,work);
    return t;
}
// Same migrations, ledger, traffic, ownership and final census as Year.
// No roster work: these transfers use handles, never the row payload.
Trial regional(const Population& residents,Executor& pool,U32 days,U32 method,U32 run) {
    const auto bands=Scenario::residence(30'000'000,4,true);
    regions::Fabric f(30'000'000,4,true,true,true,bands.offsets);
    f.initialize(residents);
    if (method&1) require(f.prepare_hubs(),"route index unavailable");
    f.reuse_transfers((method&6)!=0,(method&4)!=0);
    Trial t;
    t.batches=t.visits=Tick{days}*Population::period;
    regions::Fabric::Timing sum;
    const auto cpu=bench::cpu_ms();
    const auto start=ThreadWork::sample();
    Stopwatch watch;
    for (Tick at=1;at<=t.visits;++at) {
        regions::Fabric::Timing sample;
        f.step(at,pool,nullptr,&sample);
        sum.departure+=sample.departure;
        sum.traffic+=sample.traffic;
        sum.integral+=sample.integral;
        sum.ownership+=sample.ownership;
    }
    const auto ms=watch.ms();
    const auto work=ThreadWork::since(start);
    const auto used=bench::cpu_ms()-cpu;
    t.digest=f.audit(residents,f.signature());
    t.events=f.delivered_hops();
    t.objects=f.unloaded();
    std::cout<<"dep_ms="<<sum.departure<<" traffic_ms="<<sum.traffic
             <<" integral_ms="<<sum.integral<<" ownership_ms="<<sum.ownership
             <<" indexed_transfers="<<f.indexed_transfers()<<'\n';
    result(run,method,t,ms,used,work);
    return t;
}
Trial local(Executor& pool,U32 width,U32 days,U32 method,U32 run) {
    using namespace daily;
    Settlements towns(basin_bands({30'000'000,30'000,4,40,solar_spread}));
    Methods{8,37}.apply(towns);
    towns.active_mask((method&1)!=0,(method&16)!=0);
    if (method&2) towns.reuse_networks(true);
    if (method&4) towns.plan_method(PlanMethod::attributes);
    if (method&8) towns.plan_method(PlanMethod::departures);
    Trial t;
    const auto cpu=bench::cpu_ms();
    const auto start=ThreadWork::sample();
    Stopwatch watch;
    const auto end=Tick{days}*Population::period;
    while (towns.now()<end) {
        ++t.batches;
        const auto portion=towns.window(pool,std::min(towns.now()+width,end));
        t.visits+=portion.wakes;
        t.objects+=portion.owners;
    }
    const auto ms=watch.ms();
    const auto work=ThreadWork::since(start);
    const auto used=bench::cpu_ms()-cpu;
    require(towns.now()==end && t.visits==towns.visited(),"town visits");
    t.digest=towns.audit();
    t.events=towns.admissions();
    result(run,method,t,ms,used,work);
    return t;
}
}
int main(int argc,char** argv) try {
    using namespace lab;
    require(argc>=8,"usage: temporal_parts kind lanes days width repeats reference method...");
    const auto kind=number(argv[1],0,3),lanes=number(argv[2],1,32),days=number(argv[3],1,360);
    const auto width=number(argv[4],1,256),repeats=number(argv[5],1,100);
    require(!kind || lanes==1,"individual city needs one lane");
    Executor pool(lanes);
    std::vector<U32> methods;
    for (int i=6;i<argc;++i) {
        const auto option=number(argv[i],0,kind==3?7:kind?127:27);
        methods.push_back(option);
    }
    std::cout<<"micro="<<kind<<" lanes="<<lanes<<" days="<<days<<" width="<<width
             <<" repeats="<<repeats<<" methods="<<methods.size()<<std::endl;
    Population residents;
    if (kind==3) residents.rows.append(30'000'000);
    std::optional<Trial> reference;
    for (U32 i=0;i<repeats;++i) {
        for (auto m:methods) {
            const auto trial=kind==3?regional(residents,pool,days,m,i):
                kind?cities(kind,days,m,i):local(pool,width,days,m,i);
            require(!reference || *reference==trial,"independent component divergence");
            reference=trial;
        }
        std::reverse(methods.begin(),methods.end());
    }
    memory();
    std::cout<<"isolated=1 comparisons="<<repeats*methods.size()-1<<" differences=0 result=PASS\n";
} catch (const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
