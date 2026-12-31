#pragma once
#include "ss_options.hpp"
#include "ss_clock.hpp"

namespace lab::bench {
// Coverage counts logical ticks once. Latency samples are indivisible host
// commits. Never duplicate an amortized duration into a step histogram.
struct TemporalClock {
    // Sample only at report boundaries. GetSystemTimes sums every logical
    // processor in this processor group. Its interval includes the host's
    // save/load pause, so report raw process time for that same interval.
    // These counters never enter the committed-rate denominator.
    struct Host {
        U64 capacity{},busy{};
        static Host read() noexcept {
#ifdef _WIN32
            FILETIME idle{},kernel{},user{};
            if (GetSystemTimes(&idle,&kernel,&user)) {
                auto ticks=[](const FILETIME& t){return (U64{t.dwHighDateTime}<<32)+t.dwLowDateTime;};
                const auto all=ticks(kernel)+ticks(user);
                if (all>=ticks(idle)) return {all,all-ticks(idle)};
            }
#endif
            return {};
        }
    };
    Host host=Host::read();
    double excluded_cpu{};

    Samples commits;
    Tick steps{},previous{},max_steps{};
    U64 periods{},previous_batches{},checkpoints{},peak_cycles{};
    double last{},last_cpu{},slowest=std::numeric_limits<double>::max(),pure{};
    double people{},city{},region{},jobs{},commands{},primary{},town{},wait{},finish{};
    // One row per actual start phase. A command may produce a one-off
    // split (e.g. the checkpoint on day zero). Never divide a large
    // indivisible commit across invented step samples.
    struct Phase {
        U64 count{},ticks{};
        double wall{},primary{},people{},cities{},regions{},work{},town{},tail{};
        std::array<double,4> routes{};
    };
    std::vector<Phase> phase;
    void add(Tick count,const WindowTrace& span,double elapsed,U64 cycles,bool profile) {
        commits.add(elapsed);
        pure+=elapsed;
        steps+=count;
        max_steps=std::max(max_steps,count);
        peak_cycles=std::max(peak_cycles,cycles);
        if (!profile) return;
        people+=span.people;
        city+=span.city;
        region+=span.regions;
        jobs+=span.jobs;
        commands+=span.commands;
        const auto& t=span.trace;
        primary+=t.work;
        town+=t.town_end-t.town_start;
        wait+=std::max(0.,t.town_end-t.work);
        finish+=elapsed-std::max(t.town_end,t.work);
        if (t.counters) {
            if (phase.empty()) phase.resize(Population::period);
            auto& slot=phase[(steps-count)%Population::period];
            ++slot.count;
            slot.ticks+=count;
            slot.wall+=elapsed;
            slot.primary+=t.work;
            slot.people+=span.people;
            slot.cities+=span.city;
            slot.regions+=span.regions;
            slot.work+=span.jobs;
            slot.town+=t.town_end-t.town_start;
            slot.tail+=std::max(0.,t.town_end-t.work);
            for (U32 i=0;i<slot.routes.size();++i) slot.routes[i]+=t.lane[i].settled-t.lane[i].enter;
        }
    }
    void cut(const Timeline& clock) {
        const auto wall=clock.start.ms()-clock.excluded;
        const auto cpu=cpu_ms()-clock.cpu-clock.excluded_cpu;
        const auto current=Host::read();
        const auto elapsed=wall-last;
        const auto rate=static_cast<double>(steps-previous)*1000./elapsed;
        ++periods;
        slowest=std::min(slowest,rate);
        std::cout<<std::fixed<<std::setprecision(6)
                 <<"temporal_day="<<steps/Population::period<<" steps="<<steps-previous
                 <<" wall_ms="<<elapsed<<" cpu_ms="<<cpu-last_cpu<<" steps_per_s="<<rate
                 <<" commits="<<commits.data.size()-previous_batches;
        if (host.capacity && current.capacity>host.capacity && current.busy>=host.busy) {
            const auto capacity=static_cast<double>(current.capacity-host.capacity)*.0001;
            const auto busy=static_cast<double>(current.busy-host.busy)*.0001;
            const auto process=cpu-last_cpu+clock.excluded_cpu-excluded_cpu;
            std::cout<<" capacity_ms="<<capacity<<" busy_incl_save_ms="<<busy
                     <<" process_incl_save_ms="<<process
                     <<" other_pct="<<std::max(0.,busy-process)*100./capacity;
        }
        std::cout<<std::endl;
        host=current;
        excluded_cpu=clock.excluded_cpu;
        last=wall;
        last_cpu=cpu;
        previous=steps;
        previous_batches=commits.data.size();
    }
    void report(const Timeline& clock,const RegisteredScenario& owner,const Scenario& state,U32 days) const {
        const auto stats=owner.stats();
        const auto& w=stats.windows;
        const auto& g=owner.grouped();
        require(steps==Tick{days}*Population::period && steps==stats.completed && previous==steps &&
               w.range_ticks+w.singles==steps && commits.data.size()==w.ranges+w.singles &&
               stats.joins==(stats.independent_lanes?commits.data.size():0),"invalid window accounting");
        U64 releases=0,arrivals=0;
        if (state.districts) {
            // The final audit proved all inter-regional trips drained.
            releases+=state.districts->delivered_hops();
            arrivals+=state.districts->unloaded();
        }
        for (const auto& c:state.cities) {
            releases+=c.hops;
            arrivals+=U64{days}*c.delivered;
            if (c.back) {
                releases+=c.back->hops;
                arrivals+=U64{days}*c.back->arrived;
            }
        }
        if (state.settlements) {
            releases+=state.settlements->admissions();
            arrivals+=state.settlements->totals().arrived;
        }
        const auto completed=state.workshops?state.workshops->completions():0;
        commits.print("commit_latency");
        for (U32 i=0;i<phase.size();++i) {
            const auto& s=phase[i];
            if (s.count) std::cout<<"commit_phase="<<i<<" count="<<s.count<<" ticks="<<s.ticks
                <<" wall="<<s.wall<<" primary="<<s.primary<<" people="<<s.people<<" city="<<s.cities
                <<" region="<<s.regions<<" jobs="<<s.work<<" town="<<s.town<<" wait="<<s.tail
                <<" city0="<<s.routes[0]<<" city1="<<s.routes[1]<<" city2="<<s.routes[2]<<" city3="<<s.routes[3]<<'\n';
        }
        std::cout<<"window_exec="<<commits.data.size()<<" ranges="<<w.ranges<<" range_ticks="<<w.range_ticks
                 <<" singles="<<w.singles<<" idle_system_ticks="<<w.idle_ticks<<" batch_calls="<<w.bulk_calls
                 <<" batch_ticks="<<w.batch_ticks<<" max_steps="<<max_steps<<" host_saves="<<checkpoints
                 <<" runtime_events="<<w.events<<" town_owners="<<g.owners<<" town_wakes="<<g.wakes
                 <<" town_blocks="<<g.blocks<<" primary_ticks="<<stats.systems.front().calls
                 <<" parallel_ranges="<<w.parallel_ranges<<" parallel_ticks="<<w.parallel_ticks
                 <<" assisted_ranges="<<w.assisted_ranges<<" loans="<<w.loans<<'\n';
        std::cout<<"window_cuts=1";
        constexpr std::string_view keys[]={"request","bound","command","action","external","observation",
            "save","migration","feedback","missing","dependency","stale"};
        static_assert(std::size(keys)==static_cast<std::size_t>(WindowCut::count));
        for (std::size_t i=0;i<w.cuts.size();++i) std::cout<<' '<<keys[i]<<'='<<w.cuts[i];
        std::cout<<'\n';
        std::cout<<"releases="<<releases<<" arrivals="<<arrivals<<" completions="<<completed
                 <<" events_per_s="<<static_cast<double>(releases+arrivals+completed)*1000./last<<'\n';
        if (primary) {
            std::cout<<"phase_totals_ms=1 input="<<commands<<" people="<<people<<" city="<<city
                     <<" region="<<region<<" jobs="<<jobs<<" primary="<<primary<<" town="<<town
                     <<" tail_wait="<<wait<<" finish="<<finish<<" max_primary_work="<<peak_cycles
                     <<" unit="<<ThreadWork::unit<<'\n';
        }
        std::cout<<"temporal_steps="<<steps<<" advance_wall_ms="<<last<<" advance_cpu_ms="<<last_cpu
                 <<" commit_ms="<<pure<<" host_ms="<<last-pure<<" checkpoint_excluded_ms="<<clock.excluded
                 <<" checkpoint_cpu_ms="<<clock.excluded_cpu<<" windows="<<periods
                 <<" advance_steps_per_s="<<static_cast<double>(steps)*1000./last
                 <<" worst_steps_per_s="<<slowest<<" result=PASS\n";
    }
};
} // namespace lab::bench
