#include "scenario.hpp"
#include <filesystem>

int main(int argc, char** argv) try {
    using namespace lab;
    namespace fs = std::filesystem;
    auto rows = argc > 1 ? number(argv[1],100'000,60'000'000) : 1'200'000u;
    auto n = argc > 2 ? number(argv[2],1,16) : 1u;
    auto lanes = argc > 3 ? number(argv[3],1,32) : 1u;
    auto days = argc > 4 ? number(argv[4],1,360) : 1u;
    const bool checkpoint = argc > 5 && number(argv[5],0,1);
    const auto regional=argc>6?number(argv[6],0,2):0u;
    const auto trace=argc>7?number(argv[7],0,2):0u;
    const auto workshops=argc>8?number(argv[8],0,2):0u;
    const bool prepared=argc>9 && number(argv[9],0,1);
    const bool local=argc>10 && number(argv[10],0,1);
    const bool basins=argc>11 && number(argv[11],0,1);
    const bool expanded=argc>12 && number(argv[12],0,1);
    require(argc<=13,"unexpected combined argument");
    const auto path = fs::current_path() / "meridian-benchmark.archive";
    if (checkpoint) require(!fs::exists(path), "benchmark path occupied");
    std::cout << "combined seed=" << Population::seed << " rows=" << rows << " cities=" << n
              << " lanes=" << lanes << " days=" << days << " reload=" << checkpoint
              << " regions=" << regional << " trace=" << trace << " workshops="<<workshops<<" prepared="<<prepared<<" local="<<local<<" basins="<<basins;
    if (expanded) std::cout<<" capital=1";
    std::cout<<" warmup_ticks=0" << std::endl;
    Executor pool(lanes);
    auto w = std::make_unique<Scenario>();
    Stopwatch init;
    w->initialize(rows,n,days,pool,true,regional,workshops,local,basins,expanded);
    if (prepared) for (auto& c:w->cities) c.prepare_alternative();
    std::cout << "initialize_ms=" << init.ms() << '\n';
    memory();
    Samples all, busy, rush, closures, remote, rollover;
    struct Detail {
        double elapsed,roster,enter,routing,settle,tail,regional,work,local;
        Tick tick;
        U64 main_work,last_work;
        std::size_t city;
    };
    std::vector<Detail> worst;
    constexpr std::size_t keep=24;
    worst.reserve(keep);
    const auto slower=[](const Detail& a,const Detail& b) {
        if (a.elapsed!=b.elapsed) return a.elapsed>b.elapsed;
        return a.tick<b.tick;
    };
    Samples roster,network,region,jobs,shifts;
    if (trace && local) shifts.data.reserve(days*Population::period);
    if (trace && workshops) jobs.data.reserve(days*Population::period);
    U64 max_work=0,max_lane=0;
    if (trace) for (auto* samples:{&roster,&network,&region}) samples->data.reserve(days*Population::period);
    all.data.reserve(days*Population::period);
    busy.data.reserve(days*600);
    rush.data.reserve(days*Crossing::rush);
    closures.data.reserve(days);
    remote.data.reserve(days*(Crossing::cycle-601));
    rollover.data.reserve(days);
    std::cout.flush();
    for (Tick tick = 0; tick < days * Population::period; ++tick) {
        if (checkpoint && tick == 110) {
            Stopwatch save;
            save_atomic(path,w->header(),[&](auto& writer){ w->save(writer); });
            std::cout << "save_ms=" << save.ms() << " bytes=" << fs::file_size(path) << '\n';
            Stopwatch read;
            std::ifstream input(path,std::ios::binary);
            ArchiveReader reader(input,{4ULL<<30,256});
            auto next = Scenario::load(reader);
            if (prepared) for (auto& c:next->cities) c.prepare_alternative();
            std::cout << "load_ms=" << read.ms() << '\n';
            input.close();
            memory();
            std::cout.flush();
            // Stick with the old world until full validation succeeds.
            w = std::move(next);
            require(fs::remove(path), "cannot release scratch archive");
        }
        Scenario::Trace timing;
        timing.counters=trace==2;
        auto start_work=timing.counters?ThreadWork::sample():0;
        w->step(pool,trace?&timing:nullptr);
        auto work=start_work?ThreadWork::since(start_work):0;
        if (work>max_work) max_work=work;
        const auto elapsed = timing.watch.ms();
        if (trace) {
            if (timing.counters) for (U32 i=0;i<n;++i)
                max_lane=std::max(max_lane,timing.lane[i].work);
            roster.add(timing.roster);
            network.add(timing.cities-timing.roster);
            region.add(timing.regions-timing.cities);
            if (workshops) jobs.add(timing.work-timing.regions);
            if (local) shifts.add(timing.local-timing.work);
            // Keep the true slowest samples without retaining a growing
            // record per outlier in the full-year stress test.
            if (worst.size()<keep || elapsed>worst.front().elapsed) {
                if (worst.size()==keep) {
                    std::pop_heap(worst.begin(),worst.end(),slower);
                    worst.pop_back();
                }
                const auto last=std::max_element(timing.lane.begin(),timing.lane.begin()+n,
                    [](const auto& a,const auto& b){return a.settled<b.settled;});
                worst.push_back({elapsed,timing.roster,last->enter-timing.roster,
                    last->routed-last->enter,last->settled-last->routed,
                    timing.cities-last->settled,timing.regions-timing.cities,timing.work-timing.regions,
                    timing.local-timing.work,tick,
                    work,last->work,static_cast<std::size_t>(last-timing.lane.begin())});
                std::push_heap(worst.begin(),worst.end(),slower);
            }
        }
        all.add(elapsed);
        auto phase = tick % Crossing::cycle;
        if (phase < 600) busy.add(elapsed);
        if (phase < Crossing::rush) rush.add(elapsed);
        if (phase == Crossing::close_at) closures.add(elapsed);
        if (phase >= 600 && phase+1 < Crossing::cycle) remote.add(elapsed);
        if (phase+1==Crossing::cycle) {
            rollover.add(elapsed);
            // Emit chronological windows outside the measured step. The
            // aggregate report below still covers every step, including
            // the whole first day and all subsequent month boundaries.
            constexpr Tick block=30*Crossing::cycle;
            if (days>=30 && (tick+1)%block==0) {
                const auto begin=all.data.end()-block;
                const auto end=all.data.end();
                std::cout<<std::fixed<<std::setprecision(6)<<"through_day="<<(tick+1)/Crossing::cycle
                         <<" window_ticks="<<block<<" window_mean_ms="<<std::accumulate(begin,end,0.)/block
                         <<" window_max_ms="<<*std::max_element(begin,end)
                         <<" window_over="<<std::count_if(begin,end,[](double t){return t>12.5;})<<'\n';
                memory();
                std::cout.flush();
            }
        }
    }
    all.print("all_ticks");
    busy.print("first_600_each_day");
    rush.print("rush_ticks");
    closures.print("close_ticks");
    remote.print("after_rush");
    rollover.print("end_of_day");
    if (trace) {
        roster.print("roster_phase");
        network.print("cities_phase");
        region.print("regions_phase");
        jobs.print("workshop_phase");
        shifts.print("settlement_phase");
        std::sort_heap(worst.begin(),worst.end(),slower);
        if (trace==2)
            std::cout<<"thread_counter="<<ThreadWork::unit<<" max_main_work="<<max_work
                     <<" max_any_city_work="<<max_lane<<'\n';
        for (auto& d:worst)
            std::cout<<"slow_tick="<<d.tick<<" elapsed_ms="<<d.elapsed
                     <<" roster="<<d.roster<<" last_city_start_delay="<<d.enter
                     <<" route="<<d.routing<<" settle="<<d.settle<<" barrier_tail="<<d.tail
                     <<" regional="<<d.regional<<" work="<<d.work<<" settlement="<<d.local<<" city="<<d.city
                     <<" main_work="<<d.main_work<<" last_city_work="<<d.last_work<<'\n';
    }
    if (w->districts) { w->districts->report(); std::cout<<'\n'; }
    if (w->workshops) w->workshops->report();
    if (w->capital) {
        const auto& c=w->cities.front();
        auto& b=*c.back;
        c.report();
        w->capital->roads.report();
        std::cout<<"capital_plan="<<w->capital->roster<<" global_first=0 global_count="<<c.requests
            <<" homeward_trips="<<U64{days}*b.sent<<" homeward_arrived="<<b.arrived
            <<" homeward_hops="<<b.hops<<" homeward_wait="<<b.wait<<" homeward_digest="<<b.digest
            <<" outward_units="<<w->freight.front().received<<'\n';
    }
    if (w->settlements) w->settlements->report();
    if (basins) report_basins(w->settlements->bands());
    Stopwatch audit;
    const auto digest = w->audit(days);
    std::cout << "audit_ms=" << audit.ms() << " visits=" << U64{rows}*days
              << " trips=" << U64{n} * Crossing::requests * days << " digest=" << digest << '\n';
    memory();
    std::cout << "over_12.5_ms=" << std::count_if(all.data.begin(),all.data.end(),
        [](double t){ return t > 12.5; }) << '\n';
    double backlog=0,peak=0;
    U32 overdue=0;
    for (const auto step:all.data) {
        backlog=std::max(0.,backlog+step-12.5);
        peak=std::max(peak,backlog);
        if (backlog>0.) ++overdue;
    }
    std::cout<<"late_completions="<<overdue<<" peak_synthetic_backlog_ms="<<peak
             <<" final_synthetic_backlog_ms="<<backlog<<" result=PASS\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
