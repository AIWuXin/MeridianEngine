#include "crossing.hpp"

int main(int argc, char** argv) try {
    using namespace lab;
    const bool closure = argc < 2 || number(argv[1],0,1) == 1;
    const bool restore = argc > 2 && number(argv[2],0,1) == 1;
    const auto budget = argc > 3 ? number(argv[3],1,UINT32_MAX) : UINT32_MAX;
    const auto runs = argc > 4 ? number(argv[4],1,1000) : 1u;
    const auto index = argc > 5 ? number(argv[5],0,2) : 0u;
    Samples steps,rush,closures,drain,build;
    std::uint64_t reference=0;
    std::cout<<"traffic closure="<<closure<<" reload="<<restore<<" decision_limit="<<budget
             <<" runs="<<runs<<" overlay="<<(index==1)<<" prepared="<<(index==2)<<" warmup_ticks=0\n";
    for (unsigned i=0;i<runs;++i) {
        Crossing city(42);
        if (index) {
            Stopwatch prepare;
            if (index==2) city.prepare_alternative();
            else require(city.transport.prepare_routes(UINT32_MAX,std::array<LinkId,2>{0,1}),"route index");
            build.add(prepare.ms());
        }
        double elapsed=0.;
        for (unsigned t=0;t<6000 && city.delivered!=city.requests;++t) {
            if (restore && t==110) {
                Stopwatch checkpoint;
                require(city.transport.restore(city.transport.snapshot()),"restore failed");
                if (!i) std::cout<<"checkpoint_ms="<<checkpoint.ms()<<'\n';
            }
            Stopwatch timer;
            city.step(closure,budget);
            const auto ms=timer.ms();
            steps.add(ms);
            elapsed+=ms;
            if (t<city.rush) rush.add(ms);
            if (t==city.close_at) closures.add(ms);
        }
        drain.add(elapsed);
        require(city.delivered==city.requests,"not drained within one cycle");
        if (budget==UINT32_MAX) {
            require(!city.peak_pending,"unintended decision queue");
            if (closure) require(city.affected && city.in_flight_at_close,
                "test fixture must close a live bottleneck");
        }
        if (!i) { reference=city.digest; city.report(); }
        require(city.digest==reference,"unstable traffic replay");
    }
    build.print(index==2?"prepare_alternative":"prepare_shortcuts");
    steps.print("active_ticks");
    rush.print("rush_ticks");
    closures.print("tick_100");
    drain.print("one_rush_to_drain");
    memory();
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
