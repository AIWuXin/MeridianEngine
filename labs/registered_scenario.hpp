#pragma once

#include "scenario.hpp"
#include <meridian/runtime.hpp>

namespace lab {
// The host already owns a large, field-checked archive and input calendar.
// Register channels, not a second copy of those data. All five stages share
// exactly the business functions used by Scenario::step.
class RegisteredScenario {
    enum : ResourceId { people=1, streets, regions_index, work, local };
    Runtime schedule_;
    Scenario* state_{};
    Scenario::Trace* timing_{};
    proof::StepLog* log_{};
    bool attached_{};
    U64 restores_{};
public:
    RegisteredScenario(U32 lanes,U32 secondary)
        :schedule_({Population::seed,Scenario::content,lanes,secondary}) {
        for (ResourceId id=people;id<=local;++id) schedule_.channel(id);
        schedule_.system({10,{},{people}},[this](const StepView& view) {
            view.require(people,true);
            state_->roster_step(view.tick(),view.workers(),timing_);
        });
        schedule_.system({20,{people,regions_index},{streets,work},{10}},[this](const StepView& view) {
            view.require(streets,true);
            state_->city_step(view.tick(),view.workers(),timing_,log_);
        });
        schedule_.system({30,{streets},{regions_index},{20}},[this](const StepView& view) {
            view.require(regions_index,true);
            state_->regional_step(view.workers(),timing_,log_);
        });
        schedule_.system({40,{streets},{work},{30}},[this](const StepView& view) {
            view.require(work,true);
            state_->workshop_step(timing_,log_);
            if (timing_) timing_->work=timing_->watch.ms();
        });
        // The regional fixture excludes all of the fixed local commuters
        // from migration. No mobile owner index is borrowed here.
        schedule_.system({50,{},{local},{},{},{},secondary?Partition::independent:Partition::primary},
            [this](const StepView& view) {
                view.require(local,true);
                if (timing_) timing_->town_start=timing_->watch.ms();
                if (state_->settlements)
                    state_->settlements->step(view.workers(),log_?&log_->wakes:nullptr,log_ && log_->delay);
                if (timing_) timing_->town_end=timing_->watch.ms();
            });
        schedule_.start();
    }
    Executor& primary() {return schedule_.primary();}
    // Called by the archive owner only after loading and validating a world.
    void attach(const Scenario& state) {
        if (attached_) ++restores_;
        schedule_.resume_external(state.calendar.now());
        attached_=true;
    }
    void step(Scenario& state,Executor& pool,Scenario::Trace* trace,proof::StepLog* log) {
        std::lock_guard guard(state.boundary_);
        if (!attached_) attach(state);
        require(schedule_.now()==state.calendar.now(),"runtime and host clock disagree");
        state.begin_step(pool,trace);
        state_=&state;
        timing_=trace;
        log_=log;
        struct Retire {
            RegisteredScenario& ref;
            ~Retire() {ref.state_=nullptr;ref.timing_=nullptr;ref.log_=nullptr;}
        } release_host{*this};
        require(schedule_.step() && schedule_.now()==state.calendar.now(),"runtime did not commit a full step");
        if (trace) trace->local=trace->watch.ms();
        state.complete_=true;
    }
    void report(Tick count,const Scenario& state) const {
        const auto stats=schedule_.stats();
        require(stats.completed==count && stats.systems.size()==5 && stats.boundary==state.calendar.now(),
                "runtime dispatch omitted");
        std::cout<<"runtime_steps="<<stats.completed<<" runtime_boundary="<<stats.boundary
                 <<" archive_schema="<<state.header().schema<<" reattached="<<restores_
                 <<" primary="<<stats.primary_lanes<<" independent="<<stats.independent_lanes
                 <<" joins="<<stats.joins<<" fallback_steps="<<stats.fallback_steps;
        for (const auto& item:stats.systems) {
            require(item.calls==count,"missing registered phase");
            std::cout<<" system_"<<item.id<<'='<<item.calls;
        }
        std::cout<<'\n';
    }
};
} // namespace lab
