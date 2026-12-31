#include "scenario.hpp"
#include "ss_clock.hpp"
#ifndef MERIDIAN_SS_REFERENCE
#include "ss_options.hpp"
#include "temporal.hpp"
#include "temporal_clock.hpp"
#include "temporal_history.hpp"
#include "comparison.hpp"
#ifdef _WIN32
#include "lane_placement.hpp"
#endif
#endif
#include <filesystem>

int main(int argc, char** argv) try {
    using namespace lab;
    Stopwatch process;
#ifndef MERIDIAN_SS_REFERENCE
    const bool registered=argc>1 && std::string_view(argv[argc-1])=="--runtime";
    if (registered) --argc;
    const auto temporal=Temporal::parse(argc,argv);
#ifdef _WIN32
    const bool physical=argc>1 && std::string_view(argv[argc-1])=="--physical-primary";
    const bool pinned=argc>1 && std::string_view(argv[argc-1])=="--pin-lanes";
    const bool by_class=argc>1 && std::string_view(argv[argc-1])=="--group-town-cores";
    if (physical || pinned || by_class) --argc;
#endif
    const bool check_history=argc>1 && std::string_view(argv[argc-1])=="--history";
    if (check_history) --argc;
#endif
    namespace fs = std::filesystem;
    auto rows = argc > 1 ? number(argv[1],100'000,60'000'000) : 1'200'000u;
    auto n = argc > 2 ? number(argv[2],1,16) : 1u;
    auto lanes = argc > 3 ? number(argv[3],1,32) : 1u;
#ifdef MERIDIAN_SS_REFERENCE
    constexpr U32 max_days=360;
#else
    constexpr U32 max_days=BridgePlan::max_days;
#endif
    auto days = argc > 4 ? number(argv[4],1,max_days) : 1u;
    const Tick steps=Tick{days}*Population::period;
    const bool checkpoint = argc > 5 && number(argv[5],0,1);
    const auto regional=argc>6?number(argv[6],0,2):0u;
    const auto trace=argc>7?number(argv[7],0,2):0u;
    const auto workshops=argc>8?number(argv[8],0,2):0u;
    const bool prepared=argc>9 && number(argv[9],0,1);
    const bool local=argc>10 && number(argv[10],0,1);
    const bool basins=argc>11 && number(argv[11],0,1);
    const bool expanded=argc>12 && number(argv[12],0,1);
#ifdef MERIDIAN_SS_REFERENCE
    require(argc<=13,"unexpected reference argument");
    constexpr Tick checkpoint_tick=110;
#else
    const Methods methods{argc>13?number(argv[13],1,65536):12,
                          argc>14?number(argv[14],0,Methods::supported):Methods::defaults};
    const auto town_lanes=argc>15?number(argv[15],0,lanes-1):0u;
    const Tick checkpoint_tick=argc>16?number(argv[16],1,static_cast<U32>(steps-1)):110;
    require(argc<=17 && (!town_lanes || local) && (argc<=16 || checkpoint),"unexpected combined argument");
    methods.validate();
#endif
    const auto path = fs::current_path() / "meridian-benchmark.archive";
    if (checkpoint) require(!fs::exists(path), "benchmark path occupied");
    std::cout << "combined seed=" << Population::seed << " rows=" << rows << " cities=" << n
              << " lanes=" << lanes << " days=" << days << " reload=" << checkpoint
              << " regions=" << regional << " trace=" << trace << " workshops="<<workshops<<" prepared="<<prepared<<" local="<<local<<" basins="<<basins;
    if (expanded) std::cout<<" capital=1";
#ifndef MERIDIAN_SS_REFERENCE
    methods.print();
    std::cout<<" main_lanes="<<lanes-town_lanes<<" town_lanes="<<town_lanes;
    if (argc>16) std::cout<<" checkpoint_tick="<<checkpoint_tick;
#endif
    std::cout<<" warmup_ticks=0" << std::endl;
#ifdef MERIDIAN_SS_REFERENCE
    Executor pool(lanes);
#else
    require(!temporal.enabled(Temporal::windows) || registered,"windows need the registered host");
    temporal.print();
    Executor::WorkerSetup setup;
#ifdef _WIN32
    // Optional lab-only experiment. One logical processor on each fast
    // core for the primary pool. The other pool may use the rest of the
    // process mask, including siblings. No CPU or thread priority changes.
    std::optional<bench::OnCores> owner;
    if (pinned || by_class) {
        require(registered && temporal.enabled(Temporal::windows),"lane placement needs a runtime window");
        setup=bench::place_lanes(lanes,town_lanes,owner,by_class);
    } else if (physical) {
        const auto shape=bench::Placement::choose(2);
        const auto first=lanes-town_lanes;
        const auto primary=shape.physical;
        const auto town=shape.permitted&~primary;
        require(registered && first && town_lanes && temporal.enabled(Temporal::windows) && town,
                "primary placement needs a split runtime window");
        owner.emplace(primary);
        std::cout<<"layout=1 primary_mask="<<primary<<" town_mask="<<town
                 <<" owner_mask="<<primary<<std::endl;
        setup=[=](U32 i){
            require(SetThreadAffinityMask(GetCurrentThread(),i<first?primary:town)!=0,"pinning worker");
        };
    }
#endif
    Execution dispatch(lanes,town_lanes,registered,temporal.enabled(Temporal::split),
                       temporal.enabled(Temporal::flows),temporal.policy(),setup);
    auto& pool=dispatch.main;
#endif
    auto w = std::make_unique<Scenario>();
    Stopwatch init;
    w->initialize(rows,n,days,pool,true,regional,workshops,local,basins,expanded);
#ifndef MERIDIAN_SS_REFERENCE
    methods.apply(*w);
    temporal.apply(*w);
#endif
    if (prepared) for (auto& c:w->cities) c.prepare_alternative();
    std::cout << "initialize_ms=" << init.ms() << '\n';
    memory();
    Samples all, busy, rush, closures, remote, rollover;
    struct Detail {
        double elapsed,roster,enter,routing,settle,tail,regional,work,local;
        Tick tick;
        U64 main_work,last_work;
        std::size_t city;
        double town_start{},town_span{},region_span{},job_span{};
    };
    std::vector<Detail> worst;
    constexpr std::size_t keep=24;
    worst.reserve(keep);
    const auto slower=[](const Detail& a,const Detail& b) {
        if (a.elapsed!=b.elapsed) return a.elapsed>b.elapsed;
        return a.tick<b.tick;
    };
    Samples roster,network,region,jobs,shifts;
    Samples town_span,region_span,job_span,chain;
    // Keep the original exact percentiles up to 360 days. For longer
    // runs release each 30-day sample set after reporting it.
    const bool segmented=days>360;
#ifndef MERIDIAN_SS_REFERENCE
    const bool history=(segmented || check_history) && local && regional && workshops && expanded;
    require(!check_history || (history && checkpoint),"history requires a full fixture with a checkpoint");
#endif
    const U32 retained=segmented?30:days;
    auto distribution=[&] {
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
            town_span.print("settlement_span");
            region_span.print("region_span");
            job_span.print("workshop_span");
            chain.print("primary_chain");
        }
        if (segmented) for (auto* s:{&all,&busy,&rush,&closures,&remote,&rollover,&roster,
                                     &network,&region,&jobs,&shifts,&town_span,&region_span,
                                     &job_span,&chain}) s->data.clear();
    };
    if (trace && local) shifts.data.reserve(retained*Population::period);
    if (trace && workshops) jobs.data.reserve(retained*Population::period);
    U64 max_work=0,max_lane=0;
    if (trace) for (auto* samples:{&roster,&network,&region}) samples->data.reserve(retained*Population::period);
#ifndef MERIDIAN_SS_REFERENCE
    if (trace && (town_lanes || (methods.flags&Methods::parallel_jobs))) {
        for (auto* samples:{&town_span,&region_span,&job_span,&chain})
            samples->data.reserve(retained*Population::period);
    }
#endif
    all.data.reserve(retained*Population::period);
    busy.data.reserve(retained*600);
    rush.data.reserve(retained*Crossing::rush);
    closures.data.reserve(retained);
    remote.data.reserve(retained*(Crossing::cycle-601));
    rollover.data.reserve(retained);
    std::cout.flush();
#ifndef MERIDIAN_SS_REFERENCE
    bench::TemporalClock spans;
#endif
    bench::Timeline measured;
    for (Tick tick = 0; tick < steps; ++tick) {
        if (checkpoint && tick==checkpoint_tick) {
            Stopwatch paused;
            const auto saved_cpu=bench::cpu_ms();
            Stopwatch save;
            save_atomic(path,w->header(),[&](auto& writer){ w->save(writer); });
            std::cout << "save_ms=" << save.ms() << " bytes=" << fs::file_size(path) << '\n';
            Stopwatch read;
            std::ifstream input(path,std::ios::binary);
            ArchiveReader reader(input,{4ULL<<30,256});
#ifdef MERIDIAN_SS_REFERENCE
            auto next = Scenario::load(reader);
#else
            auto next = Scenario::load(reader,history?Scenario::Reader::reference:Scenario::Reader::standard);
#endif
#ifndef MERIDIAN_SS_REFERENCE
            if (history) {
                std::cout<<"history_first_load_ms="<<read.ms()<<'\n';
                bench::after_reload(*w,*next,temporal);
                next.reset();
                read=Stopwatch{};
                std::ifstream again(path,std::ios::binary);
                ArchiveReader second(again,{4ULL<<30,256});
                next=Scenario::load(second);
            }
            methods.apply(*next);
            temporal.apply(*next);
            dispatch.attach(*next);
#endif
            if (prepared) for (auto& c:next->cities) c.prepare_alternative();
            std::cout << "load_ms=" << read.ms() << '\n';
            input.close();
#ifndef MERIDIAN_SS_REFERENCE
            if (argc>16) {
                Stopwatch verify;
                std::cout<<"resumed_tick="<<next->calendar.now();
                compare(*next,path);
                std::cout<<" checkpoint_compare_ms="<<verify.ms()<<'\n';
            }
#endif
            memory();
            std::cout.flush();
            // Stick with the old world until full validation succeeds.
            w = std::move(next);
            require(fs::remove(path), "cannot release scratch archive");
            measured.excluded_cpu+=bench::cpu_ms()-saved_cpu;
            measured.excluded+=paused.ms();
        }
#ifndef MERIDIAN_SS_REFERENCE
        if (temporal.enabled(Temporal::windows)) {
            // A host return, a day boundary and a synchronous capture all
            // require complete state, however much a solver can look ahead.
            const auto day_end=(tick/Population::period+1)*Population::period;
            const auto until=checkpoint && tick<checkpoint_tick?std::min(day_end,checkpoint_tick):day_end;
            WindowTrace span;
            span.trace.profile=trace!=0;
            span.trace.counters=trace==2;
            const auto started=span.trace.counters?ThreadWork::sample():0;
            const auto result=dispatch.runtime->window(*w,std::min<Tick>(temporal.width,until-tick),trace?&span:nullptr);
            const auto cycles=started?ThreadWork::since(started):0;
            spans.add(result.steps,span,span.trace.watch.ms(),cycles,trace!=0);
            tick+=result.steps-1;
            if (checkpoint && tick+1==checkpoint_tick) ++spans.checkpoints;
            if (tick+1==day_end && (day_end%(30*Population::period)==0 || day_end==steps)) {
                if (history) bench::history_segment(*w);
                spans.cut(measured);
            }
            continue;
        }
#endif
        Scenario::Trace timing;
        timing.counters=trace==2;
        auto start_work=timing.counters?ThreadWork::sample():0;
#ifdef MERIDIAN_SS_REFERENCE
        w->step(pool,trace?&timing:nullptr);
#else
        dispatch.step(*w,trace?&timing:nullptr);
#endif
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
#ifndef MERIDIAN_SS_REFERENCE
            if (town_lanes || (methods.flags&Methods::parallel_jobs)) {
                if (local) town_span.add(timing.town_end-timing.town_start);
                if (regional) region_span.add(timing.regions-timing.region_start);
                if (workshops) job_span.add(timing.work_end-timing.work_start);
                chain.add(timing.work);
            }
#endif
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
#ifndef MERIDIAN_SS_REFERENCE
                auto& d=worst.back();
                d.town_start=timing.town_start;
                d.town_span=timing.town_end-timing.town_start;
                d.region_span=timing.regions-timing.region_start;
                d.job_span=timing.work_end-timing.work_start;
#endif
                std::push_heap(worst.begin(),worst.end(),slower);
            }
        }
        all.add(elapsed);
        measured.add(elapsed);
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
#ifndef MERIDIAN_SS_REFERENCE
            if (history && (tick+1==steps || (tick+1)%block==0)) bench::history_segment(*w);
#endif
            if (tick+1==steps || (tick+1)%block==0) measured.cut((tick+1)/Crossing::cycle);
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
            if (segmented && (tick+1==steps || (tick+1)%block==0)) {
                std::cout<<"segment_end="<<tick+1<<" segment_size="<<all.data.size()<<'\n';
                distribution();
            }
        }
    }
    if (!segmented) distribution();
    if (trace && !worst.empty()) {
        std::sort_heap(worst.begin(),worst.end(),slower);
        if (trace==2)
            std::cout<<"thread_counter="<<ThreadWork::unit<<" max_main_work="<<max_work
                     <<" max_any_city_work="<<max_lane<<'\n';
        for (auto& d:worst)
            std::cout<<"slow_tick="<<d.tick<<" elapsed_ms="<<d.elapsed
                     <<" roster="<<d.roster<<" last_city_start_delay="<<d.enter
                     <<" route="<<d.routing<<" settle="<<d.settle<<" barrier_tail="<<d.tail
                     <<" regional="<<d.regional<<" work="<<d.work<<" settlement="<<d.local<<" city="<<d.city
                     <<" main_work="<<d.main_work<<" last_city_work="<<d.last_work
                     <<" town_start="<<d.town_start<<" town_span="<<d.town_span
                     <<" region_span="<<d.region_span<<" job_span="<<d.job_span<<'\n';
    }
    if (w->districts) { w->districts->report(); std::cout<<'\n'; }
    if (w->workshops) w->workshops->report();
#ifndef MERIDIAN_SS_REFERENCE
    if (w->workshops) std::cout<<"ordered_joins="<<w->workshops->ordered_batches()
        <<" sorted_joins="<<w->workshops->sorted_batches()<<'\n';
#endif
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
    std::cout<<"program_ms="<<process.ms()<<" process_cpu_ms="<<bench::cpu_ms()<<'\n';
#ifndef MERIDIAN_SS_REFERENCE
    dispatch.report(steps,*w);
    temporal.report(*w);
    if (temporal.enabled(Temporal::windows)) {
        spans.report(measured,*dispatch.runtime,*w,days);
        return 0;
    }
#endif
    measured.print();
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
