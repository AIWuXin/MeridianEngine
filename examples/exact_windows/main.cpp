// An independent C++20 host. The engine knows nothing about the alarm or
// its effects. The alarm and all pending inputs belong to the archive.
#include <meridian/runtime.hpp>
#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace meridian;

struct Alarm {
    Tick due=90;
    std::uint32_t rings{};
    void step(const StepView& view) {
        if (view.tick()>UINT64_MAX-90) throw std::overflow_error("alarm out of range");
        // A reschedule command supersedes even an alarm due at this tick.
        for (const auto& c:view.commands()) {
            if (c.arguments.size()!=1 || c.arguments[0]<view.tick()) throw std::logic_error("bad alarm");
            due=c.arguments.front();
            view.emit(1);
        }
        if (view.tick()==due) {
            view.emit(100 + ++rings);
            due+=90;
        }
    }
};

void ensure(bool ok) {
    if (!ok) throw std::logic_error("unexpected boundary or alarm");
}
struct Output {
    std::vector<Event> events;
    RuntimeStats counters;
};
Output simulate(bool optIn) {
    Runtime sim;
    sim.resource(1,Alarm{},1,[](const Alarm& a,ArchiveWriter& w,std::uint32_t& tag) {
        w.begin({tag++,1,12});
        w.integer(a.due);
        w.integer(a.rings);
        w.end();
    },[](ArchiveReader& r,std::uint32_t& tag,std::uint32_t version) {
        if (version!=1 || r.expect(tag++).bytes!=12) throw ArchiveError("alarm schema");
        Alarm a{r.integer<Tick>(),r.integer<std::uint32_t>()};
        r.end();
        return a;
    });
    sim.system({10,{},{1}},[](const StepView& v){v.write<Alarm>(1).step(v);});
    if (optIn) {
        sim.declare_window(10,[](const BoundaryView& v,Tick) {
            return WindowHint{v.read<Alarm>(1).due,WindowMode::idle};
        });
    }
    sim.start();
    const std::array<std::uint32_t,1> at{50};
    const std::array<Command,1> commands{{{{37,0,1,0,8},at}}};
    ensure(sim.submit(commands));
    auto alarm=[&] {
        Alarm a;
        sim.inspect<Alarm>(1,[&](const Alarm& state){a=state;});
        return a;
    };
    Output out;
    while (sim.now()<250) {
        const auto before=sim.now();
        auto result=sim.advance_window(250-before);
        ensure(result.steps && sim.now()==before+result.steps);
        if (optIn && before==0) {
            ensure(sim.now()==37 && alarm().due==90 && result.events.empty());
            std::cout<<"before_input="<<sim.now()<<" due="<<alarm().due<<'\n';
        }
        if (!optIn) {
            ensure(result.steps==1);
            if (!before) ensure(result.cut==WindowCut::missing && result.limited_by==10);
        }
        out.events.insert(out.events.end(),result.events.begin(),result.events.end());
    }
    ensure(alarm().rings==3 && sim.events().empty());
    out.counters=sim.stats();
    return out;
}

int main() try {
    const auto reference=simulate(false),fast=simulate(true);
    ensure(fast.events==reference.events && fast.events.size()==4 &&
           fast.events[0].tick==37 && fast.events[1].tick==50 &&
           fast.events[2].tick==140 && fast.events[3].tick==230);
    ensure(fast.counters.systems.at(0).calls==4 && reference.counters.systems.at(0).calls==250);
    std::cout<<"boundary="<<fast.counters.boundary<<" events="<<fast.events.size()
             <<" calls="<<fast.counters.systems.at(0).calls
             <<" undeclared_calls="<<reference.counters.systems.at(0).calls
             <<" result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
