#include "regional_fabric.hpp"
#include <filesystem>
#include <fstream>

namespace {
using namespace lab;
using namespace lab::regions;
namespace fs=std::filesystem;
struct Scratch {
    fs::path path;
    explicit Scratch(fs::path p) : path(std::move(p)) {
        require(!fs::exists(path),"checkpoint path occupied");
    }
    ~Scratch() { std::error_code ec; fs::remove(path,ec); }
};

void reload(Fabric& model,const Population& people) {
    model.check();
    const auto suffix=std::to_string(Clock::now().time_since_epoch().count());
    Scratch file(fs::current_path()/("regional-"+suffix+".bin"));
    Stopwatch timer;
    const auto id=save_atomic(file.path,{7,people.rows.size(),restart},[&](ArchiveWriter& out) {
        U32 tag=1;
        model.freeze().write(out,tag);
    });
    const auto saved=timer.ms();
    Stopwatch loading;
    std::ifstream input(file.path,std::ios::binary);
    ArchiveReader r(input);
    U32 tag=1;
    model.read(r,tag,people);
    r.finish();
    require(r.identity()==id,"invalid restored image");
    std::cout<<"subsystem_reload_tick="<<restart<<" open_trips="<<model.active()
             <<" bytes="<<fs::file_size(file.path)<<" save_ms="<<saved
             <<" load_ms="<<loading.ms()<<'\n';
}
}
int main(int argc,char** argv) try {
    const auto rows=argc>1?number(argv[1],600'000,30'000'000):1'200'000;
    const auto lanes=argc>2?number(argv[2],1,16):4;
    const bool checkpoint=argc>3 && number(argv[3],0,1);
    const bool eager=argc>4 && number(argv[4],0,1);
    const auto large=rows>=1'200'000?4u:1u;
    Executor pool(lanes);
    Stopwatch init;
    Population people;
    people.initialize(rows,pool);
    const bool geo_routes=argc>5 && number(argv[5],0,1);
    Fabric model(rows,large,false,geo_routes);
    model.initialize(people,true,eager);
    std::cout<<"rows="<<rows<<" groups="<<model.districts()<<" large_groups="<<large
             <<" fleet_slots="<<fleets<<" lanes="<<lanes<<" seed="<<Population::seed
             <<" init_ms="<<init.ms()<<" eager_cross_check="<<eager<<" warmup=0\n";
    memory();
    Samples steps,ports;
    for (U32 t=1;t<=period;++t) {
        Stopwatch timer;
        people.step(t-1,pool);
        const auto moved=model.step(t,pool);
        steps.add(timer.ms());
        if (moved) ports.add(steps.data.back());
        if (t%1000==0) model.check();
        if (checkpoint && t==restart) reload(model,people);
    }
    std::cout<<"forced_close_ms="<<steps.data.back()<<'\n';
    steps.print("daily_steps");
    ports.print("movement_steps");
    const auto digest=model.audit(people,people.audit(1));
    model.report();
    std::cout<<" digest="<<digest<<" result=PASS\n";
    memory();
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
