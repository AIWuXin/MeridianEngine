// A variable-speed host. Frame time grants work, only fully committed
// steps consume it. The example supplies fixed frame times for replay.
#include <meridian/runtime.hpp>
#include <meridian/scheduled.hpp>
#include <meridian/time.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace meridian;
using namespace std::chrono_literals;

namespace {
void check(bool ok) {
    if (!ok) throw std::logic_error("inconsistent host timeline");
}

struct Meter {
    std::uint64_t amount{};
    std::uint32_t rate=2;
    void add(Tick ticks) {
        if (rate && ticks>(UINT64_MAX-amount)/rate) throw std::overflow_error("meter");
        amount+=ticks*rate;
    }
};

void change_rate(Runtime& sim,Tick at,std::uint32_t rate) {
    const std::array<Command,1> input{{{{at,0,1,0,rate}}}};
    check(sim.submit(input)); // consumed by step at, never on arrival at its boundary
}
} // namespace

int main() try {
    Runtime sim;
    // The meter and the queued commands belong to the same archive.
    sim.resource(1,Meter{},1,[](const Meter& m,ArchiveWriter& out,std::uint32_t& tag) {
        out.begin({tag++,1,12});
        out.integer(m.amount);
        out.integer(m.rate);
        out.end();
    },[](ArchiveReader& in,std::uint32_t& tag,std::uint32_t version) {
        if (version!=1 || in.expect(tag++).bytes!=12) throw ArchiveError("meter schema");
        Meter m{in.integer<std::uint64_t>(),in.integer<std::uint32_t>()};
        in.end();
        return m;
    });
    sim.system({10,{},{1}},[](const StepView& v) {
        auto& meter=v.write<Meter>(1);
        for (const auto& cmd:v.commands()) {
            meter.rate=cmd.event.payload;
            v.emit(meter.rate);
        }
        meter.add(1);
    });
    sim.declare_window(10,[](const BoundaryView&,Tick end) {
        return WindowHint{end,WindowMode::batch};
    },[](const StepView& v) {
        v.write<Meter>(1).add(v.end()-v.tick()); // no command inside this interval
    });
    sim.start();
    change_rate(sim,37,3);

    // Immutable input. Finishing early never permits an early rate change.
    const std::array<std::uint32_t,3> inputs{2,1,1};
    ScheduledTask<std::uint32_t> job(0,120,[inputs](WorkPermit& permit) {
        std::uint32_t sum=0;
        for (auto value:inputs) {
            if (!permit.acquire()) return std::uint32_t{0};
            sum+=value;
        }
        return sum;
    });

    FixedClock clock(20);
    WindowResult output;
    std::vector<Event> events;
    Meter displayed;
    auto frame=[&](std::chrono::milliseconds elapsed,std::uint32_t speed) {
        sim.pause(speed==0);
        clock.accrue(elapsed,speed);
        Tick budget=std::min<Tick>(20,clock.due()); // carry any surplus to the next frame
        while (budget) {
            auto limit=std::min<Tick>(8,budget);
            if (job.pending()) limit=std::min(limit,job.due()-sim.now());
            sim.advance_window_into(output,limit);
            if (!output.steps) break; // paused or stopped, do not discard debt
            clock.consume(output.steps);
            budget-=output.steps;
            events.insert(events.end(),output.events.begin(),output.events.end());
            Meter committed;
            sim.inspect<Meter>(1,[&](const Meter& m){committed=m;});
            if (job.pending()) {
                auto next=job.advance_wait(sim.now(),4ms,[snapshot=displayed] {
                    // A real host can service input from its previous projection here.
                    check(snapshot.rate!=0);
                });
                if (next) {
                    check(sim.now()==job.due() && committed.rate==3 && committed.amount==323);
                    change_rate(sim,job.due(),*next);
                }
            }
            displayed=committed;
        }
    };

    frame(25ms,1);
    check(sim.now()==0 && clock.interpolation()==0.5);
    frame(25ms,1);
    frame(750ms,4);
    check(sim.now()==21 && clock.due()==40);
    frame(900ms,0);
    check(sim.paused() && sim.now()==21 && clock.due()==40);
    frame(0ms,1);
    frame(750ms,8);
    while (clock.due()) {
        const auto before=sim.now();
        frame(0ms,1);
        check(sim.now()>before);
    }
    // Independent per-tick calculation from the specified logical inputs.
    std::uint64_t reference=0;
    for (Tick t=0;t<181;++t) reference+=t<37?2u:t<120?3u:4u;
    check(!job.pending() && sim.now()==181 && displayed.amount==reference);
    check(events.size()==2 && events[0].tick==37 && events[0].payload==3 &&
          events[1].tick==120 && events[1].payload==4 && sim.stats().windows.ranges>0);
    sim.request_stop();
    frame(50ms,1);
    check(clock.due()==1 && sim.now()==181);
    std::cout<<"boundary="<<sim.now()<<" amount="<<displayed.amount<<" events="<<events.size()
             <<" paused_debt=40 delivery="<<job.due()<<" stopped_debt="<<clock.due()<<" result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
