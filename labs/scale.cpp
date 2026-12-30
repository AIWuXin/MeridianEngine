#include "population.hpp"

int main(int argc, char** argv) try {
    using namespace lab;
    const auto n = argc > 1 ? number(argv[1], 4, 60'000'000) : 1'200'000u;
    const auto lanes = argc > 2 ? number(argv[2], 1, 32) : 1u;
    const auto days = argc > 3 ? number(argv[3], 1, 360) : 1u;
    std::cout << "scale seed=" << Population::seed << " rows=" << n << " groups=" << n / 4
              << " lanes=" << lanes << " days=" << days << " warmup_ticks=0"
              << " column_bytes=" << 44ULL * n << " generation_bytes=" << 5ULL * n << '\n';
    Executor pool(lanes);
    Population world;
    Stopwatch init;
    world.initialize(n, pool);
    std::cout << "initialize_ms=" << init.ms() << '\n';
    memory();
    Samples ticks;
    ticks.data.reserve(days * Population::period);
    Stopwatch total;
    for (Tick t = 0; t < days * Population::period; ++t) {
        Stopwatch timer;
        world.step(t, pool);
        ticks.add(timer.ms());
    }
    const auto elapsed = total.ms();
    ticks.print("population");
    Stopwatch audit;
    const auto digest = world.audit(days);
    std::cout << "run_ms=" << elapsed << " audit_ms=" << audit.ms()
              << " visits=" << U64{n} * days << " digest=" << digest << '\n';
    memory();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
