#pragma once

#include "city_streams.hpp"
#include <meridian/runtime.hpp>

namespace lab {
// The host already owns a large, field-checked archive and input calendar.
// Register channels, not a second copy of those data. All five stages share
// exactly the business functions used by Scenario::step.
struct WindowTrace {
    Scenario::Trace trace;
    double begin{},commands{},people{},city{},regions{},jobs{};
    void collect() {
        commands+=trace.commands-begin;
        people+=trace.roster-trace.commands;
        city+=trace.cities-trace.roster;
        regions+=trace.regions-trace.region_start;
        jobs+=trace.work_end-trace.work_start;
        begin=trace.work;
    }
};
class RegisteredScenario {
    enum : ResourceId { people=1, streets, regions_index, work, local };
    Runtime schedule_;
    Scenario* state_{};
    Scenario::Trace* timing_{};
    proof::StepLog* log_{};
    bool attached_{};
    U64 restores_{};
    bool windowing_{},input_ready_{};
    const bool split_,parallel_surge_;
    std::unique_ptr<CityStreams> flows_;
    // During the morning surge the city phase needs the whole primary
    // executor. After that, roster and region can run as isolated strands.
    WindowMode strand(const BoundaryView& b) const noexcept {
        return split_ && (parallel_surge_ || b.tick()%Crossing::cycle>=600)?
            WindowMode::parallel:WindowMode::ordered;
    }
    // The fabric excludes all of these immutable intervals from every
    // migration. Check every departure while both writers are stopped,
    // inside the host boundary guard. No live membership or page view
    // is carried across a fork.
    struct Travel {
        U32 outward{},back{};
    };
    std::array<Travel,16> counts_{};
    void remember(const Scenario& state,bool reset) {
        require(state.cities.size()<=counts_.size(),"too many city ranges");
        for (U32 i=0;i<state.cities.size();++i) {
            const auto& c=state.cities[i];
            counts_[i]=reset?Travel{}:Travel{c.sent,c.back?c.back->sent:0};
        }
    }
    void verify(const Scenario& state) const {
        if (!state.districts) return;
        for (U32 i=0;i<state.cities.size();++i) {
            const auto& c=state.cities[i];
            const auto [outward,back]=counts_[i];
            if (outward!=c.sent) state.districts->verify_departures(state.population,i,outward,c.sent);
            if (c.back && back!=c.back->sent)
                state.districts->verify_departures(state.population,i,back,c.back->sent);
        }
    }
    Tick window_start_{};
    WindowTrace* window_trace_{};
    WindowReceipts* receipts_{};
    daily::Settlements::SpanStats grouped_{};
    proof::StepLog* events(Tick t) const {
        return windowing_ && log_?log_+(t-window_start_):log_;
    }
    void produce(const StepView& view) {
        view.require(streets,true);
        const auto start=timing_?timing_->watch.ms():0.;
        const auto input=input_ready_?std::span<const Event>{state_->batch}:std::span<const Event>{};
        flows_->produce(*state_,view,input,events(view.tick()),receipts_,timing_ && timing_->counters?timing_:nullptr);
        if (timing_) {
            timing_->cities=timing_->watch.ms();
            if (window_trace_) window_trace_->city+=timing_->cities-start;
        }
    }
public:
    RegisteredScenario(U32 lanes,U32 secondary,bool split=false,bool flows=false,WorkerLending lend=WorkerLending::disabled,
                       const Executor::WorkerSetup& setup={})
        :schedule_({Population::seed,Scenario::content,lanes,secondary,false,0,lend}),split_(split),
         parallel_surge_(lanes-secondary>=4),flows_(flows?std::make_unique<CityStreams>():nullptr) {
        require(!flows || split,"traffic streams need detached ownership");
        for (ResourceId id=people;id<=local;++id) schedule_.channel(id);
        schedule_.system({10,{},{people}},[this](const StepView& view) {
            view.require(people,true);
            const auto start=split_ && timing_?timing_->watch.ms():0.;
            if (windowing_ && !input_ready_)
                require(state_->begin_step(view.workers(),timing_,true)==view.tick(),"primary window drift");
            state_->roster_step(view.tick(),view.workers(),timing_);
            if (split_ && window_trace_) {
                window_trace_->commands+=input_ready_?timing_->commands:timing_->start_roster-start;
                window_trace_->people+=timing_->roster-timing_->start_roster;
            }
        });
        schedule_.system(flows?SystemSpec{20,{},{streets}}:
            split?SystemSpec{20,{},{streets,work}}:SystemSpec{20,{people,regions_index},{streets,work},{10}},
            [this](const StepView& view) {
                if (flows_) return produce(view);
                view.require(streets,true);
                if (split_) {
                    // A nonempty command batch forces a single step. No
                    // access to the concurrently owned calendar otherwise.
                    const auto input=input_ready_?std::span<const Event>{state_->batch}:std::span<const Event>{};
                    const auto start=timing_?timing_->watch.ms():0.;
                    state_->city_step<true>(view.tick(),view.workers(),timing_,events(view.tick()),input);
                    if (window_trace_) window_trace_->city+=timing_->cities-start;
                } else state_->city_step(view.tick(),view.workers(),timing_,events(view.tick()));
                if (receipts_) for (U32 i=0;i<state_->cities.size();++i)
                    receipts_->collect(*state_,i,view.tick());
            });
        schedule_.system(split?SystemSpec{30,{},{regions_index}}:SystemSpec{30,{streets},{regions_index},{20}},
            [this](const StepView& view) {
                view.require(regions_index,true);
                state_->regional_step(view.workers(),timing_,events(view.tick()),view.tick()+1);
                if (receipts_) receipts_->regions.at(view.tick()-window_start_)=state_->districts->signature();
                if (split_ && window_trace_) window_trace_->regions+=timing_->regions-timing_->region_start;
            });
        schedule_.system({40,{streets},{work},{split?20u:30u}},[this](const StepView& view) {
            view.require(work,true);
            if (flows_) {
                view.require(streets);
                if (timing_) timing_->work_start=timing_->watch.ms();
                flows_->consume(*state_,view,events(view.tick()));
                if (timing_) timing_->work_end=timing_->watch.ms();
            } else state_->workshop_step(timing_,events(view.tick()),view.tick()+1);
            if (receipts_) receipts_->work.at(view.tick()-window_start_)=state_->workshops->signature();
            if (timing_) timing_->work=timing_->watch.ms();
            if (window_trace_) {
                if (split_) window_trace_->jobs+=timing_->work_end-timing_->work_start;
                else window_trace_->collect();
            }
        });
        // The regional fixture excludes all of the fixed local commuters
        // from migration. No mobile owner index is borrowed here.
        schedule_.system({50,{},{local},{},{},{},secondary?Partition::independent:Partition::primary},
            [this](const StepView& view) {
                view.require(local,true);
                if (timing_) timing_->town_start=timing_->watch.ms();
                if (state_->settlements) {
                    auto* log=events(view.tick());
                    const auto before=state_->settlements->visited();
                    state_->settlements->step(view.workers(),log?&log->wakes:nullptr,log && log->delay);
                    if (receipts_) receipts_->towns.at(view.tick()-window_start_)=
                        {state_->settlements->totals(),state_->settlements->active()};
                    const auto n=state_->settlements->visited()-before;
                    grouped_.owners+=n;
                    grouped_.wakes+=n;
                }
                if (timing_) timing_->town_end=timing_->watch.ms();
            });
        schedule_.declare_window(10,[this](const BoundaryView& b,Tick) {
            return WindowHint{input_ready_?b.tick():state_->calendar.next_deadline(),
                              strand(b),WindowCut::command};
        });
        schedule_.declare_window(20,[this](const BoundaryView& b,Tick end) {
            const auto day=b.tick()/Crossing::cycle*Crossing::cycle;
            for (const auto phase:{Crossing::reopen_at,Crossing::return_at,Tick{Crossing::cycle}})
                if (day+phase>=b.tick()) end=std::min(end,day+phase);
            return WindowHint{end,flows_?WindowMode::producer:WindowMode::ordered,WindowCut::external};
        },[this](const StepView& v){produce(v);});
        schedule_.declare_window(30,[this](const BoundaryView& b,Tick end) {
            const auto day=b.tick()/Crossing::cycle*Crossing::cycle;
            for (auto phase:{regions::closure-1,regions::opening-1})
                if (day+phase>=b.tick()) end=std::min(end,day+phase);
            return WindowHint{end,strand(b),WindowCut::external};
        });
        schedule_.declare_window(40,[this](const BoundaryView& b,Tick end) {
            const auto close=b.tick()/Crossing::cycle*Crossing::cycle+Crossing::cycle-1;
            return WindowHint{std::min(end,close),flows_?WindowMode::consumer:WindowMode::ordered,WindowCut::action};
        });
        schedule_.declare_window(50,[this](const BoundaryView& b,Tick end) {
            if (!state_->settlements || !state_->settlements->supports_window())
                return WindowHint{b.tick(),WindowMode::ordered,WindowCut::missing};
            if (!state_->districts || !state_->districts->anchored())
                return WindowHint{b.tick(),WindowMode::ordered,WindowCut::migration};
            return WindowHint{end,WindowMode::batch};
        },[this](const StepView& v) {
            v.require(local,true);
            if (timing_) timing_->town_start=timing_->watch.ms();
            auto log=log_?std::span{log_,static_cast<std::size_t>(v.end()-v.tick())}:std::span<proof::StepLog>{};
            auto samples=receipts_?std::span{receipts_->towns}.first(v.end()-v.tick()):std::span<daily::LocalReceipt>{};
            const auto work_done=state_->settlements->window(v.workers(),v.end(),log,samples);
            grouped_.owners+=work_done.owners;
            grouped_.wakes+=work_done.wakes;
            grouped_.blocks+=work_done.blocks;
            if (timing_) timing_->town_end=timing_->watch.ms();
        });
        schedule_.start(setup);
    }
    Executor& primary() {return schedule_.primary();}
    // Called by the archive owner only after loading and validating a world.
    void attach(const Scenario& state) {
        if (attached_) ++restores_;
        if (flows_) flows_->attach(state);
        schedule_.resume_external(state.calendar.now());
        attached_=true;
    }
    void step(Scenario& state,Executor& pool,Scenario::Trace* trace,proof::StepLog* log) {
        std::lock_guard guard(state.boundary_);
        if (!attached_) attach(state);
        require(schedule_.now()==state.calendar.now(),"runtime and host clock disagree");
        const auto tick=state.begin_step(pool,trace);
        if (split_) {
            input_ready_=true;
            remember(state,tick%Crossing::cycle==0 && tick);
        }
        state_=&state;
        timing_=trace;
        log_=log;
        struct Retire {
            RegisteredScenario& ref;
            ~Retire() {ref.state_=nullptr;ref.timing_=nullptr;ref.log_=nullptr;}
        } release_host{*this};
        require(schedule_.step() && schedule_.now()==state.calendar.now(),"runtime did not commit a full step");
        if (split_) verify(state);
        if (trace) trace->local=trace->watch.ms();
        state.complete_=true;
    }
    // One complete host barrier. The two groups own disjoint mutable
    // state. Only the primary pops the host calendar. During this call it
    // must not inspect the local clock, even at a one-tick fallback.
    WindowResult window(Scenario& state,Tick limit,WindowTrace* profile=nullptr,
                         std::span<proof::StepLog> log={},bool observe_each=false,WindowReceipts* receipts=nullptr) {
        std::lock_guard guard(state.boundary_);
        if (!attached_) attach(state);
        const auto now=state.calendar.now();
        require(state.complete_ && schedule_.now()==now &&
            (!state.settlements || state.settlements->now()==now),"host window clock mismatch");
        require(now<state.horizon() && limit && (log.empty() || log.size()>=std::min(limit,Runtime::max_window)),
                "invalid host window");
        auto* trace=profile?&profile->trace:nullptr;
        if (receipts) receipts->reset(state,now,std::min(limit,Runtime::max_window));
        // Preserve the old duplicate-key rejection boundary. A due host
        // command always forces a single ordinary callback per system.
        const auto input=state.calendar.next_deadline()==now;
        if (input) state.begin_step(primary(),trace);
        if (split_) remember(state,now && now%Crossing::cycle==0);
        windowing_=true;
        input_ready_=input;
        window_start_=now;
        state_=&state;
        timing_=trace;
        window_trace_=profile;
        receipts_=receipts;
        log_=log.empty()?nullptr:log.data();
        struct Retire {
            RegisteredScenario& ref;
            ~Retire() {
                ref.state_=nullptr;
                ref.timing_=nullptr;
                ref.window_trace_=nullptr;
                ref.receipts_=nullptr;
                ref.log_=nullptr;
                ref.windowing_=false;
            }
        } release_host{*this};
        try {
            auto result=schedule_.advance_window(std::min(limit,state.horizon()-now),observe_each);
            require(result.steps && schedule_.now()==now+result.steps && state.calendar.now()==schedule_.now() &&
                    (!state.settlements || state.settlements->now()==schedule_.now()),"incomplete host interval");
            if (split_) {
                verify(state);
                if (trace) trace->work=std::max({trace->roster,trace->regions,trace->work});
            }
            if (trace) trace->local=trace->watch.ms();
            state.complete_=true;
            return result;
        } catch (...) {
            state.complete_=false;
            throw;
        }
    }
    RuntimeStats stats() const {return schedule_.stats();}
    const auto& grouped() const noexcept {return grouped_;}
    void report(Tick count,const Scenario& state) const {
        const auto stats=schedule_.stats();
        require(stats.completed==count && stats.systems.size()==5 && stats.boundary==state.calendar.now(),
                "runtime dispatch omitted");
        if (flows_) flows_->report();
        std::cout<<"runtime_steps="<<stats.completed<<" runtime_boundary="<<stats.boundary
                 <<" archive_schema="<<state.header().schema<<" reattached="<<restores_
                 <<" primary="<<stats.primary_lanes<<" independent="<<stats.independent_lanes
                 <<" joins="<<stats.joins<<" fallback_steps="<<stats.fallback_steps;
        for (const auto& item:stats.systems) {
            const auto covered=item.calls-item.bulk_calls+item.batch_ticks;
            require(covered==count,"missing registered phase");
            std::cout<<" system_"<<item.id<<'='<<item.calls;
        }
        std::cout<<'\n';
    }
};
} // namespace lab
