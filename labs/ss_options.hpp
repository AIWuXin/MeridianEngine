#pragma once

#include "registered_scenario.hpp"
#include <string_view>

namespace lab {
// Runtime choices only. Reapply at a barrier after loading another world.
// Flags never enter a content signature, rule, random key or save file.
struct Methods {
    static constexpr U32 wheel=1,parallel_jobs=2,recurring=4,ordered_joins=8;
    static constexpr U32 reuse=16,two_queues=32;
    static constexpr U32 traits=64,decisions=128,aligned=256;
    static constexpr U32 supported=wheel|parallel_jobs|recurring|ordered_joins|reuse|two_queues|traits|decisions|aligned;
    // Unqualified benchmark invocations keep the general methods.
    // The SS suite opts in to the measured configuration explicitly.
    static constexpr U32 defaults=0,candidate=wheel|recurring|two_queues;
    U32 grain=12,flags=defaults;
    void validate() const {
        require(!(flags&~supported) && (flags&(traits|decisions))!=(traits|decisions),"invalid method flags");
    }
    void apply(daily::Settlements& s) const {
        validate();
        s.grain(grain);
        s.align_results((flags&aligned)!=0);
        s.wake_wheel((flags&wheel)!=0);
        s.reuse_networks((flags&reuse)!=0);
        s.two_queues((flags&two_queues)!=0);
        s.plan_method((flags&traits)?daily::PlanMethod::attributes:
                      (flags&decisions)?daily::PlanMethod::departures:daily::PlanMethod::compute);
    }
    void apply(Scenario& s) const {
        validate();
        if (s.settlements) apply(*s.settlements);
        s.overlap_jobs((flags&parallel_jobs)!=0);
        if (s.workshops) s.workshops->methods((flags&recurring)!=0,(flags&ordered_joins)!=0);
    }
    void print() const {
        std::cout<<" grain="<<grain<<" flags="<<flags;
    }
};

// Total is the concurrency budget for simulation. Both groups include
// their own dispatchers. No standby pool or extra task per tick.
struct Execution {
    static U32 primary(U32 lanes,U32 towns) {
        require(lanes && lanes<=32 && towns<lanes,"invalid lane split");
        return lanes-towns;
    }
    std::unique_ptr<RegisteredScenario> runtime;
    std::unique_ptr<Executor> original;
    Executor& main;
    std::unique_ptr<TownLane> side;
    Execution(U32 lanes,U32 towns,bool registered=false,bool split=false,bool flows=false,WorkerLending lend=WorkerLending::disabled,
              const Executor::WorkerSetup& setup={})
        :runtime(registered?std::make_unique<RegisteredScenario>(lanes,towns,split,flows,lend,setup):nullptr),
         original(registered?nullptr:std::make_unique<Executor>(primary(lanes,towns))),
         main(registered?runtime->primary():*original) {
        if (towns && !registered) side=std::make_unique<TownLane>(towns);
    }
    void step(Scenario& s,Scenario::Trace* trace=nullptr,proof::StepLog* log=nullptr) {
        if (runtime) runtime->step(s,main,trace,log);
        else s.step(main,trace,log,side.get());
    }
    void attach(const Scenario& s) {if (runtime) runtime->attach(s);}
    void report(Tick count,const Scenario& state) const {if (runtime) runtime->report(count,state);}
};
} // namespace lab
