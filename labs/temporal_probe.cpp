// Observation only. Never use these event-copying runs for tier claims.
#include "ss_clock.hpp"
#include "ss_options.hpp"
#include <bit>
#include <memory>
#include <string>

namespace lab::probe {
struct Spans {
    U64 active{},idle{},open{},longest{},runs{};
    std::array<U64,7> bins{};
    void close() {
        if (!open) return;
        ++runs;
        longest=std::max(longest,open);
        ++bins[std::min<U64>(6,std::bit_width(open)-1)];
        open=0;
    }
    void sample(bool action) {
        if (action) {++active;close();}
        else {++open;++idle;}
    }
    void report(std::string_view name) {
        close();
        std::cout<<"span="<<name<<" required="<<active<<" idle="<<idle<<" runs="<<runs
                 <<" longest="<<longest;
        for (unsigned i=0;i<bins.size();++i) std::cout<<" ge"<<(1u<<i)<<'='<<bins[i];
        std::cout<<'\n';
    }
};
struct Cost {
    U64 samples{},waiting{},critical_town{},idle_city{};
    double ms{},input{},launch{},people{},city{},regional{},jobs{},primary{},town{},tail{},wait{},finish{};
    double travel{},freight{},dep{},net{},credit{},ownership{};
    double serial_ceiling{},perfect_pair{},intersection{},town_slack{},slack{};
    U64 words{},cities{},moves{},credits{},teams{},arrivals{},admissions{},work{},wakes{},no_traffic{};
    void add(const Scenario::Trace& t,double elapsed,const proof::StepLog* log) {
        ++samples;
        ms+=elapsed;
        input+=t.commands;
        launch+=t.start_roster-t.commands;
        people+=t.roster-t.start_roster;
        city+=t.cities-t.roster;
        regional+=t.regions-t.region_start;
        jobs+=t.work_end-t.work_start;
        primary+=t.work;
        town+=t.town_end-t.town_start;
        tail+=elapsed-t.work;
        wait+=std::max(0.,t.town_end-t.work);
        finish+=elapsed-std::max(t.work,t.town_end);
        waiting+=t.town_end>t.work;
        critical_town+=t.town_end-t.town_start>t.work;
        dep+=t.regional.departure;
        net+=t.regional.traffic;
        credit+=t.regional.integral;
        ownership+=t.regional.ownership;
        // Lower bounds on duration with the measured phase costs held fixed.
        // Charge the larger of the two chains, then hypothetically overlap
        // only region and workshop (city lends data to both).
        const auto other=t.town_end-t.town_start;
        serial_ceiling+=std::max(t.work,other);
        const auto combined=t.work-std::min(t.regions-t.region_start,t.work_end-t.work_start);
        perfect_pair+=std::max(combined,other);
        intersection+=std::max(0.,std::min(t.town_end,t.work)-t.town_start);
        town_slack+=std::max(0.,t.work-t.town_end);
        slack+=std::max(0.,other-t.work);
        for (const auto& lane:t.lane) {
            travel+=lane.routed-lane.enter;
            freight+=lane.settled-lane.routed;
        }
        if (!log) return;
        auto count=[&](const proof::TrafficLog& v) {
            admissions+=v.admissions.size();
            arrivals+=v.arrivals.size();
            words+=v.requests.size();
        };
        for (const auto& c:log->cities) {count(c);++cities;idle_city+=c.empty() && c.receipts.empty();}
        count(log->region);
        for (const auto& w:log->wakes) {count(w);no_traffic+=w.empty();}
        wakes+=log->wakes.size();
        moves+=log->moves.size();
        credits+=log->credits.size();
        teams+=log->work.joins.size();
        work+=log->work.hits.size();
    }
    void print(std::string_view name) const {
        const double k=1000./static_cast<double>(samples);
        std::cout<<"phase="<<name<<" n="<<samples<<" us="<<ms*k<<" input_us="<<input*k
                 <<" launch_us="<<launch*k<<" people_us="<<people*k<<" city_us="<<city*k
                 <<" region_us="<<regional*k<<" work_us="<<jobs*k<<" primary_us="<<primary*k
                 <<" town_us="<<town*k<<" tail_us="<<tail*k<<" positive_join_us="<<wait*k
                 <<" commit_us="<<finish*k<<" town_late="<<waiting<<" longer_town="<<critical_town
                 <<" lane_road_sum_us="<<travel*k<<" lane_freight_sum_us="<<freight*k
                 <<" dispatch_us="<<dep*k<<" unload_us="<<net*k<<" integrate_us="<<credit*k
                 <<" ownership_us="<<ownership*k<<" intersect_us="<<intersection*k
                 <<" align_us="<<serial_ceiling*k<<" overlap_us="<<perfect_pair*k
                 <<" town_slack_us="<<town_slack*k<<" primary_slack_us="<<slack*k<<'\n';
        if (cities) std::cout<<"work="<<name<<" requests="<<words<<" releases="<<admissions
                 <<" arrivals="<<arrivals<<" moves="<<moves<<" credits="<<credits
                 <<" completions="<<work<<" joins="<<teams<<" wakes="<<wakes
                 <<" wakes_without_traffic="<<no_traffic<<" city_calls="<<cities<<" no_city_traffic="<<idle_city<<'\n';
    }
};
struct Survey {
    // Count runs in the observed execution, not permission to skip. A host
    // must still account for hidden writes, timers, changes and publications.
    std::array<Spans,7> spans{};
    std::array<Cost,5> cost{};
    std::vector<Tick> previous;
    Spans quiet;
    U64 commands{},deadline{},active_roads{},arrivals{},writes{},night{},trips{},changed{},blocked{};
    U64 wake_max{},credit_max{},move_max{},hit_max{},wake_steps{},move_steps{};
    explicit Survey(const Scenario& scene):previous(scene.settlements->towns().size()) {}
    void count(Tick t,const Scenario& s,const proof::StepLog& p) {
        const auto phase=t%Population::period;
        const auto& r=p.region;
        const auto group=periodic_slice(s.population.groups.extent(),t,Population::period);
        const bool edit=!s.batch.empty() || phase==Crossing::reopen_at;
        const bool region_edit=phase+1==regions::closure || phase+1==regions::opening;
        const bool boundary=phase+1==Population::period;
        bool city=edit;
        for (const auto& c:p.cities) {
            city|=!c.empty() || !c.receipts.empty();
            arrivals+=c.arrivals.size();
            trips+=c.admissions.size();
        }
        // An existing trip might still be updating a clock or a queue even
        // if it emitted no admission. Count those ticks as active too.
        for (const auto& c:s.cities) city|=c.transport.counts().total()>0;
        const bool regional=region_edit || s.districts->busy_route() || !p.credits.empty() ||
                            !p.moves.empty() || !r.empty() || !r.receipts.empty();
        const bool due=!p.work.hits.empty();
        const bool join=!p.work.joins.empty();
        const bool local=!p.wakes.empty();
        wake_max=std::max<U64>(wake_max,p.wakes.size());
        wake_steps+=local;
        credit_max=std::max<U64>(credit_max,p.credits.size());
        move_max=std::max<U64>(move_max,p.moves.size());
        move_steps+=!p.moves.empty();
        hit_max=std::max<U64>(hit_max,p.work.hits.size());
        commands+=s.batch.size();
        deadline+=due;
        active_roads+=city;
        writes+=group.size()*4;
        changed+=p.moves.size();
        blocked+=join;
        night+=boundary;
        const bool busy=group.size() || city || regional || due || join || local || boundary;
        const std::array<bool,7> activity{group.size()!=0,city,regional,due||join||boundary,local,busy,edit||region_edit||boundary};
        for (U32 i=0;i<activity.size();++i) spans[i].sample(activity[i]);
        for (const auto& wake:p.wakes) {
            auto& end=previous.at(wake.place-s.settlements->first());
            require(end<=t,"overdue or repeated local wake");
            quiet.open=t-end;
            quiet.idle+=t-end;
            ++quiet.active;
            quiet.close();
            end=t+1;
        }
    }
    void step(Tick t,const Scenario& s,const Scenario::Trace& trace,double elapsed,const proof::StepLog* log) {
        const auto phase=t%Population::period;
        const unsigned bin=phase<200?1:phase+1==Population::period?4:
            phase<1301 || (phase>=3000 && phase<4301)?2:3;
        cost[0].add(trace,elapsed,log);
        cost[bin].add(trace,elapsed,log);
        if (log) count(t,s,*log);
    }
    void print(const Scenario& s,bool traced) {
        constexpr std::string_view names[]={"all","start","traffic","quiet","rollover"};
        for (unsigned i=0;i<cost.size();++i) if (cost[i].samples) cost[i].print(names[i]);
        if (!traced) return;
        constexpr std::string_view ids[]={"roster","city","regional","workshop","town","world","cuts"};
        for (unsigned i=0;i<spans.size();++i) spans[i].report(ids[i]);
        const auto n=s.calendar.now();
        for (auto t:previous) {
            quiet.open=n-t;quiet.idle+=quiet.open;quiet.close();
        }
        quiet.report("per_town");
        require(quiet.active==s.settlements->visited() && quiet.active+quiet.idle==previous.size()*n,
                "wake histogram drift");
        std::cout<<"roster_writes="<<writes<<" commands="<<commands<<" departure_or_active_ticks="<<active_roads
                 <<" city_landings="<<arrivals<<" city_admissions="<<trips<<" people_moved="<<changed
                 <<" due_ticks="<<deadline<<" join_ticks="<<blocked<<" midnights="<<night
                 <<" wake_steps="<<wake_steps<<" max_woken="<<wake_max<<" max_credits="<<credit_max
                 <<" move_steps="<<move_steps<<" max_moves="<<move_max<<" max_hits="<<hit_max
                 <<" observations="<<n<<'\n';
    }
};
void synthetic(const char* name,Tick period,U32 lanes) {
    constexpr Tick count=60'000;
    Runtime sim({Population::seed,1,lanes,lanes>1?lanes/2:0,true});
    sim.channel(1);
    sim.channel(2);
    std::array<U64,2> records{};
    for (U32 i=0;i!=2;++i) {
        sim.system({i+1,{},{i+1},{},{},Trigger{},i?Partition::independent:Partition::primary},
            [&,i](const StepView& s) {
                if (period && s.tick()%period==0) records[i]+=s.sample(i,0);
            });
    }
    sim.start();
    Spans spans;
    const auto cpu=bench::cpu_ms();
    Stopwatch timer;
    for (Tick t=0;t<count;++t) {
        require(sim.step(),"probe interrupted");
        spans.sample(period && t%period==0);
    }
    const auto ms=timer.ms();
    const auto stats=sim.stats();
    std::cout<<"control="<<name<<" lanes="<<lanes<<" steps="<<count<<" wall_ms="<<ms
             <<" cpu_ms="<<bench::cpu_ms()-cpu<<" joins="<<stats.joins<<" wait_ns="<<stats.wait_ns
             <<" task_ns="<<stats.systems[0].nanoseconds+stats.systems[1].nanoseconds
             <<" digest="<<(records[0]^records[1])<<'\n';
    spans.report(name);
}
} // namespace lab::probe

int main(int argc,char** argv) try {
    using namespace lab;
    std::cout<<std::fixed<<std::setprecision(6);
    if (argc==1) {
        for (U32 n:{1u,8u}) {
            probe::synthetic("empty",0,n);
            probe::synthetic("sparse",127,n);
            probe::synthetic("dense",1,n);
        }
    } else {
        const auto days=number(argv[1],1,360);
        const auto level=argc>2?number(argv[2],0,2):1u;
        const auto rows=argc>3?number(argv[3],500'000,30'000'000):30'000'000u;
        const Methods methods{8,argc>4?number(argv[4],0,Methods::supported):37};
        const auto lanes=argc>5?number(argv[5],1,32):8u;
        const auto towns=argc>6?number(argv[6],0,lanes-1):std::min(6u,lanes-1);
        const Tick count=days*Tick{Population::period};
        require(argc<=7 && towns<lanes && rows%1000==0,"usage: temporal_probe [days detail rows flags lanes towns]");
        std::cout<<"probe=year seed="<<Population::seed<<" rows="<<rows<<" days="<<days<<" detail="<<level
                 <<" lanes="<<lanes<<" town_lanes="<<towns<<" grain=8 flags="<<methods.flags<<" reload=0\n";
        Execution exec(lanes,towns,true);
        auto state=std::make_unique<Scenario>();
        Stopwatch setup;
        state->initialize(rows,4,days,exec.main,true,rows==30'000'000?2:1,1,true,true,true);
        methods.apply(*state);
        probe::Survey survey(*state);
        std::cout<<"initialize_ms="<<setup.ms()<<std::endl;
        proof::StepLog events;
        const auto cpu=bench::cpu_ms();
        Stopwatch clock;
        for (Tick t=0;t<count;++t) {
            Scenario::Trace timing;
            timing.profile=level>0;
            auto* log=level==2?&events:nullptr;
            exec.step(*state,level?&timing:nullptr,log);
            if (level) survey.step(t,*state,timing,timing.watch.ms(),log);
        }
        const auto ms=clock.ms(),taken=bench::cpu_ms()-cpu;
        if (level) survey.print(*state,level==2);
        exec.report(count,*state);
        Stopwatch audit;
        const auto digest=state->audit(days);
        std::cout<<"probe_steps="<<count<<" wall_ms="<<ms<<" cpu_ms="<<taken
                 <<" hz="<<static_cast<double>(count)*1000./ms<<" digest="<<digest
                 <<" audit_ms="<<audit.ms()<<'\n';
        memory();
    }
    std::cout<<"probe_result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
