// Independent of the Year timer. The one-settlement fixture has 1,000
// residents of whom 40 make two trips per day.
#include "ss_options.hpp"
#include "replay_check.hpp"
#include "ss_clock.hpp"
#include <sstream>

namespace {
using namespace lab;
using namespace lab::daily;
std::string encode(const Settlements& towns) {
    std::ostringstream stream(std::ios::binary);
    ArchiveWriter writer(stream,{1,towns.fingerprint(),towns.now()});
    towns.freeze().write(writer,1);
    writer.finish();
    return std::move(stream).str();
}
std::unique_ptr<Settlements> decode(const Settlements& towns) {
    std::istringstream stream(encode(towns),std::ios::binary);
    ArchiveReader reader(stream);
    auto restored=Settlements::read(reader,1,towns.bands(),false);
    reader.finish();
    require(encode(*restored)==encode(towns),"restored town differs");
    return restored;
}
}
int main(int argc,char** argv) try {
    const U32 days=argc>1?number(argv[1],1,BridgePlan::max_days):96000;
    require(argc<=2,"usage: temporal_lifetime [days]");
    Settlements towns({1000,1,0,4,250});
    Methods{8,37}.apply(towns);
    towns.active_mask(true,true);
    Executor serial(1),parallel(4);
    Tick total=Tick{days}*Population::period;
    const auto cpu=bench::cpu_ms();
    Stopwatch wall;
    U64 windows=0,checks=0,crossed=0,restores=0,admissions=0,arrivals=0;
    std::cout<<"local_lifetime="<<days<<" rows=1000 places=1 lanes=1 restore_lanes=4"
             <<" flags=37 grain=8 temporal=2176 width=256\n";
    proof::Difference diff;
    for (Tick start=0;start<total;) {
        const auto end=std::min(total,start+Tick{3000}*Population::period);
        const auto at=end-64;
        while (towns.now()<at) {
            towns.window(serial,std::min(at,towns.now()+256));
            ++windows;
        }
        auto reference=decode(towns);
        ++restores;
        diff.checkpoint=at;
        std::array<proof::StepLog,64> events;
        std::array<LocalReceipt,64> snapshots;
        towns.window(serial,end,events,snapshots);
        ++windows;
        proof::StepLog expected;
        for (U32 i=0;i<events.size();++i) {
            diff.tick=at+i;
            reference->step(parallel,&expected.wakes);
            diff.events(expected,events[i]);
            for (const auto& log:expected.wakes) {
                admissions+=log.admissions.size();
                arrivals+=log.arrivals.size();
            }
            require(snapshots[i].totals==reference->totals() && snapshots[i].load==reference->active(),
                    "wrong intermediate lifetime receipt");
            ++checks;
        }
        require(encode(*reference)==encode(towns),"history diverged after reader restart");
        const auto& t=towns.totals();
        require(t.sent==t.arrived+towns.active().total() && towns.now()==end,"long-term conservation");
        std::cout<<"local_boundary="<<end<<" sent="<<t.sent<<" arrived="<<t.arrived
                 <<" active="<<towns.active().total()<<" hops="<<t.hops<<" changes="<<t.changes
                 <<" receipt="<<t.digest<<" history="<<towns.audit()<<std::endl;
        crossed+=end-start;
        start=end;
    }
    const auto digest=towns.audit();
    auto full=towns.finish_open_waves();
    require(crossed==total && towns.agents()==40 && full.arrived==80ULL*days,"lost a long-term participant");
    std::cout<<std::fixed<<std::setprecision(6)<<"lifetime_ticks="<<crossed<<" batches="<<windows
             <<" reloads="<<restores<<" compared_steps="<<checks<<" admissions="<<admissions
             <<" arrivals="<<arrivals<<" digest="<<digest<<" tail_delivered="<<full.arrived
             <<" tail_digest="<<full.digest<<" wall_ms="<<wall.ms()<<" cpu_ms="<<bench::cpu_ms()-cpu
             <<" differences=0 result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
