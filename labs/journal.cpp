#include "comparison.hpp"
#include <meridian/journal.hpp>

namespace {
using namespace lab;
struct Trial {
    fs::path dir, base, first, last, middle, end;
    Trial() {
        const auto id = std::to_string(Clock::now().time_since_epoch().count());
        dir = fs::current_path()/("meridian-journal-"+id);
        base = dir/"base.bin"; middle = dir/"mid.bin"; end = dir/"end.bin";
        first = dir/"mid.log"; last = dir/"end.log";
        require(fs::create_directory(dir),"cannot reserve temporary directory");
    }
    ~Trial() {
        std::error_code ec;
        for (auto path : {&base,&middle,&end,&first,&last,&dir}) fs::remove(*path,ec);
    }
};
Journal recover(const fs::path& path,ArchiveId base,U32 cities) {
    std::ifstream file(path,std::ios::binary);
    ArchiveReader reader(file,{1024*1024,2});
    auto log=Journal::read(reader,base,Population::period,2*cities);
    for (auto e: log.commands())
        require(!e.phase && e.source<cities && !e.sequence && e.payload<=1,"invalid command");
    return log;
}
void step_to(Scenario& w,Executor& pool,Tick until,
             std::span<const Event>& commands,Journal* log=nullptr) {
    require(until>=w.calendar.now(),"cannot rewind");
    while (w.calendar.now()<until) {
        const auto tick=w.calendar.now();
        std::size_t n=0;
        while(n<commands.size() && commands[n].tick==tick) ++n;
        auto batch=commands.first(n);
        require(w.calendar.push(batch),"cannot schedule command");
        w.step(pool);
        if(log) require(log->commit(tick+1,batch),"cannot extend log");
        commands=commands.subspan(n);
    }
}
void checkpoint(const Scenario& w,const Journal& log,const fs::path& journal,
                const fs::path& baseline) {
    AsyncSaver io;
    Stopwatch start;
    require(io.submit(journal,log.header(),[snapshot=log](auto& out){snapshot.write(out);}),
        "save already pending");
    const auto submit=start.ms();
    const auto id=io.join();
    const auto written=start.ms();
    require(id.info==w.header(),"journal not at expected tick");
    Stopwatch full;
    save(w,baseline);
    const auto elapsed=full.ms();
    std::cout << "tick=" << w.header().tick << " log_submit_ms=" << submit
              << " log_total_ms=" << written << " log_bytes=" << fs::file_size(journal)
              << " full_ms=" << elapsed << " full_bytes=" << fs::file_size(baseline)
              << " saved_ms=" << elapsed-written << " external_inputs=" << log.commands().size()
              << std::endl;
}
}

int main(int argc,char** argv) try {
    using namespace lab;
    const auto rows=argc>1?number(argv[1],100'000,30'000'000):400'000;
    const auto cities=argc>2?number(argv[2],1,8):4;
    const auto workers=argc>3?number(argv[3],1,16):4;
    const auto regional=argc>4?number(argv[4],0,2):0u;
    std::cout << "journal rows=" << rows << " cities=" << cities << " seed=" << Population::seed
              << " lanes=1 replay_lanes=" << workers << " regions=" << regional << " warmup=0\n";
    Trial trial;
    ArchiveId base;
    U64 digest=0;
    {
        Executor pool(1);
        Scenario world;
        world.initialize(rows,cities,1,pool,true,regional);
        const auto cmd=world.calendar.snapshot();
        require(world.calendar.restore(0,{}),"cannot clear future input");
        Stopwatch start;
        base=save(world,trial.base);
        std::cout << "base_ms=" << start.ms() << " base_bytes=" << fs::file_size(trial.base)
                  << " checksum=" << base.checksum << std::endl;
        Journal log(base);
        std::span<const Event> commands=cmd;
        step_to(world,pool,110,commands,&log);
        checkpoint(world,log,trial.first,trial.middle);
        step_to(world,pool,Population::period,commands,&log);
        require(commands.empty(),"unapplied input");
        checkpoint(world,log,trial.last,trial.end);
        digest=world.audit(1);
    }
    Executor pool(workers);
    Stopwatch loading;
    std::ifstream file(trial.base,std::ios::binary);
    ArchiveReader reader(file,{4ULL<<30,256});
    auto restored=Scenario::load(reader);
    const auto verified=reader.identity();
    require(verified==base,"unexpected base archive");
    const auto base_ms=loading.ms();
    std::cout << "load_base_ms=" << base_ms << '\n';
    Stopwatch clock;
    const auto prefix=recover(trial.first,verified,cities);
    const auto log=recover(trial.last,verified,cities);
    const auto log_ms=clock.ms();
    require(prefix.end_tick()==110 && log.end_tick()==Population::period,"incorrect interval");
    auto inputs=log.commands();
    Stopwatch replay;
    step_to(*restored,pool,prefix.end_tick(),inputs);
    const auto middle_ms=replay.ms();
    require(inputs.empty() && log.commands().size()==prefix.commands().size() &&
            std::equal(log.commands().begin(),log.commands().end(),prefix.commands().begin(),
            [](const auto& x,const auto& y){
                return x.tick==y.tick && x.phase==y.phase && x.source==y.source &&
                       x.sequence==y.sequence && x.payload==y.payload;
            }),"invalid prefix");
    std::cout << "tick=110 replay_ms=" << middle_ms;
    compare(*restored,trial.middle);
    std::cout << std::endl;
    Stopwatch tail;
    step_to(*restored,pool,log.end_tick(),inputs);
    const auto replay_ms=middle_ms+tail.ms();
    require(restored->audit(1)==digest,"audit mismatch");
    std::cout << "tick=6000 replay_ms=" << replay_ms << " read_two_logs_ms=" << log_ms
              << " base_and_replay_ms=" << base_ms+replay_ms+log_ms;
    compare(*restored,trial.end);
    std::cout << " digest=" << digest << " result=PASS\n";
    memory();
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
