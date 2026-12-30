#include "metrics.hpp"
#include "pulse.hpp"
#include <optional>

namespace {
using namespace lab;
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
using pulse::Pulse;

}
int main(int argc,char** argv) try {
    const auto n=argc>1?number(argv[1],1,30'000'000):100'000u;
    const auto days=argc>2?number(argv[2],1,120):3u;
    const auto period=argc>3?number(argv[3],1,100'000):6000u;
    const auto layout=argc>4?number(argv[4],0,2):0u;
    const auto hold=argc>5?number(argv[5],0,period):0u;
    const auto pack=argc>6?number(argv[6],0,1):0u;
    const auto window=argc>7?number(argv[7],128,65536):32768u;
    const auto end=Tick{days}*period;
    const auto capture=std::min(Tick{period}/5,end-hold);
    std::cout<<"meters="<<n<<" cycles="<<days<<" period="<<period<<" layout="<<layout
             <<" held_ticks="<<hold<<" repack="<<pack<<" window="<<window<<" warmup_ticks=0"<<std::endl;
    Stopwatch init;
    Meters world;
    {
        std::vector<Meter> rows(n);
        for (U32 id=0;id<n;++id) {
            Pulse p(id,n,period,layout);
            rows[id]=p.sample(period-p.first,false);
        }
        world=Meters(rows);
    }
    std::cout<<"init_ms="<<init.ms()<<'\n';
    if (pack) {
        Stopwatch sort;
        world.repack(MeterLayout::deadline,window);
        std::cout<<"repack_ms="<<sort.ms()<<'\n';
    }
    memory();
    auto stats=[](const Meters& table) {
        auto u=table.storage();
        std::cout<<"deadlines="<<u.deadlines<<" rows_bytes="<<u.row_bytes
                 <<" positions_bytes="<<u.position_bytes<<" bucket_bytes="<<u.bucket_bytes
                 <<" layout_bytes="<<u.layout_bytes<<" scratch_bytes="<<u.scratch_bytes<<" reserved_bytes="<<u.reserved_bytes()<<'\n';
    };
    stats(world);
    Samples step,due,restart,copy;
    std::vector<MeterEdit> edits;
    std::optional<Meters::Frozen> frozen;
    U64 events=0,unused=0,digest=0,detached=0;
    double fork_ms=0;
    std::size_t peak=0;
    for (Tick t=1;t<=end;++t) {
        if (hold && t==capture+1) {
            Stopwatch timer;
            frozen=world.freeze();
            fork_ms=timer.ms();
        }
        Stopwatch tick;
        auto hits=world.advance(t);
        due.add(tick.ms());
        peak=std::max(peak,hits.size());
        edits.clear();
        edits.reserve(hits.size());
        U32 last=UINT32_MAX;
        for (auto hit:hits) {
            auto i=hit.id;
            Pulse p(i,n,period,layout);
            const auto day=(t-1)/period;
            const auto expected=p.sample(0,day%2==1);
            require(p.first+day*period==t && hit.rate==expected.rate && hit.target==expected.target &&
                    hit.unused==p.unused && (last==UINT32_MAX || i>last),"invalid threshold");
            last=i;
            edits.push_back({i,{hit.target,hit.target,0},p.sample(0,day%2==0)});
            unused+=hit.unused;
            digest=mix64(digest+draw(667,i,t,hit.target));
        }
        events+=hits.size();
        Stopwatch change;
        require(world.apply(edits) && world.active()==n,"restart failed");
        restart.add(change.ms());
        const auto ms=tick.ms();
        step.add(ms);
        if (frozen) {
            copy.add(ms);
            if (t==capture+hold) {
                detached=world.detached_bytes(*frozen);
                frozen.reset();
            }
        }
    }
    Stopwatch audit;
    for (U32 id=0;id<n;++id) {
        const Pulse p(id,n,period,layout);
        require(world.due(id)==end+p.first && world.at(id)==p.sample(period-p.first,days%2==1),
                "wrong final value");
    }
    const auto checked=audit.ms();
    stats(world);
    world.release_idle();
    stats(world);
    require(events==U64{n}*days,"missed boundary");
    step.print("integrate_check_and_restart");
    due.print("hit_delivery");
    restart.print("apply_next_rates");
    copy.print("during_freeze");
    const auto over=std::count_if(step.data.begin(),step.data.end(),[](double t){return t>12.5;});
    std::cout<<"fork_ms="<<fork_ms<<" detached_bytes="<<detached<<" over_12.5_ms="<<over
             <<" peak_hits="<<peak<<" events="<<events<<" unused="<<unused
             <<" audit_ms="<<checked<<" digest="<<digest<<" result=PASS\n";
    memory();
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
