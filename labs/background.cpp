#include "comparison.hpp"
#include <meridian/deadline.hpp>
#include <meridian/journal.hpp>
#include <thread>

namespace {
using namespace lab;
struct Temp {
    fs::path dir,file;
    Temp() {
        dir=fs::current_path()/("meridian-background-"+
            std::to_string(Clock::now().time_since_epoch().count()));
        file=dir/"tick-110.archive";
        require(fs::create_directory(dir),"cannot reserve temporary directory");
    }
    ~Temp() {
        std::error_code ec;
        fs::remove(file,ec);
        fs::remove(dir,ec);
    }
};
void advance(Scenario& world,Executor& pool,Tick target) {
    while (world.calendar.now()<target) world.step(pool);
}
}
int main(int argc,char** argv) try {
    using namespace lab;
    const auto rows=argc>1?number(argv[1],100'000,30'000'000):400'000;
    const auto cities=argc>2?number(argv[2],1,8):4;
    const auto lanes=argc>3?number(argv[3],1,16):4;
    const auto hz=argc>4?number(argv[4],0,1000):80;
    const auto regional=argc>5?number(argv[5],0,2):0u;
    constexpr Tick at=110;
    Temp scratch;
    Executor workers(lanes);
    std::cout<<"background rows="<<rows<<" cities="<<cities<<" lanes="<<lanes
             <<" seed="<<Population::seed<<" start_tick="<<at<<" pace_hz="<<hz
             <<" regions="<<regional<<" warmup=0\n";
    auto w=std::make_unique<Scenario>();
    w->initialize(rows,cities,1,workers,true,regional);
    advance(*w,workers,at);
    memory();
    AsyncSaver saver;
    Stopwatch clock;
    auto version=std::make_shared<const Scenario::Frozen>(w->snapshot(&workers));
    const auto captured=clock.ms();
    const auto active=w->districts?w->districts->active():0;
    require(saver.submit(scratch.file,version->header,
        [version](auto& writer){version->save(writer);}),"failed to start save");
    const auto running=clock.ms();
    Samples during;
    DeadlineWait wait;
    U32 offset=0;
    while (w->calendar.now()<Population::period && !saver.ready()) {
        if (hz) wait.until(clock.start+std::chrono::nanoseconds(1'000'000'000ULL*offset/hz));
        Stopwatch one;
        w->step(workers);
        during.add(one.ms());
        ++offset;
    }
    const auto file=saver.join();
    const auto elapsed=clock.ms();
    require(file.info.tick==at && offset,"no concurrent work");
    auto& p=w->population;
    const U64 changed=p.rows.page_count()-p.rows.shared_pages_with(version->rows);
    const U64 accounts=p.groups.page_count()-p.groups.shared_pages_with(version->groups);
    std::cout<<"capture_ms="<<captured<<" capture_and_submit_ms="<<running
             <<" ready_observed_ms="<<elapsed<<" advanced_ticks="<<offset
             <<" archive_bytes="<<fs::file_size(scratch.file)
             <<" row_pages_copied="<<changed<<" group_pages_copied="<<accounts
             <<" copied_payload_bytes="<<changed*Population::Rows::page_size*36+
                                       accounts*Population::Groups::page_size*52<<'\n';
    if (w->districts) {
        std::cout<<"regional_in_flight="<<active<<" regional_detached_payload_bytes="
                 <<w->districts->detached_bytes(*version->districts)<<'\n';
    }
    during.print("ticks_during_save");
    memory();
    version.reset();
    advance(*w,workers,Population::period);
    const auto digest=w->audit(1);
    w.reset();
    // Reconstruct a clean reference at the original tick after the source
    // has changed and been released. Compare every serialized byte.
    {
        Scenario reference;
        Executor serial(1);
        reference.initialize(rows,cities,1,serial,true,regional);
        advance(reference,serial,at);
        std::cout<<"reference_lanes=1";
        compare(reference,scratch.file);
        std::cout<<'\n';
    }
    std::ifstream stream(scratch.file,std::ios::binary);
    ArchiveReader reader(stream,{4ULL<<30,256});
    auto loaded=Scenario::load(reader);
    require(reader.identity()==file,"inconsistent file identity");
    advance(*loaded,workers,Population::period);
    require(loaded->audit(1)==digest,"background save changed result");
    std::cout<<"digest="<<digest<<" result=PASS\n";
    memory();
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
