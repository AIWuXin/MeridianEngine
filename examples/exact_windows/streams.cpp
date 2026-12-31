// Two systems, one forward edge. The source writes a counter, the sink
// needs every intermediate value. Only the two counters are persistent.
#include <meridian/window_stream.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace meridian;
using Number=std::uint64_t;

void ensure(bool ok) {
    if (!ok) throw std::logic_error("different tick, event or state");
}
void counter(Runtime& sim,ResourceId id) {
    sim.resource(id,Number{},1,[](Number n,ArchiveWriter& out,std::uint32_t& tag) {
        out.begin({tag++,1,8});
        out.integer(n);
        out.end();
    },[](ArchiveReader& in,std::uint32_t& tag,std::uint32_t version) {
        if (version!=1 || in.expect(tag++).bytes!=8) throw ArchiveError("counter schema");
        const auto n=in.integer<Number>();
        in.end();
        return n;
    });
}

class Host {
    // Scratch is local to one instance. Do not share it across simulations.
    WindowStream<Number> values;
public:
    Runtime sim;
    Host(bool fast,std::uint32_t lanes):sim({17,42,lanes}) {
        counter(sim,1);
        counter(sim,2);
        auto source=[this,fast](const StepView& v) {
            auto& n=v.write<Number>(1);
            for (const auto& cmd:v.commands()) n=cmd.arguments.front();
            n+=v.sample(7)%100;
            v.emit(static_cast<std::uint32_t>(n));
            if (!fast) return;
            // The same edge must work on a command or observation tick.
            values.begin(v);
            values.append(v.tick(),{&n,1});
        };
        sim.system({10,{},{1}},source);
        sim.system({20,{1},{2},{10}},[this,fast](const StepView& v) {
            // Reading resource 1 directly in a batch would read the future.
            // The plain reference reads it after each single step.
            const auto sample=fast?values.read(v).front():v.read<Number>(1);
            auto& sum=v.write<Number>(2);
            sum+=sample;
            v.emit(static_cast<std::uint32_t>(sum));
        });
        if (fast) {
            sim.declare_window(10,[](const BoundaryView&,Tick end) {
                return WindowHint{end,WindowMode::producer};
            },[this](const StepView& v) {
                auto& n=v.write<Number>(1);
                values.begin(v);
                for (auto t=v.tick();t<v.end();++t) {
                    n+=v.sample_at(t,7)%100;
                    values.append(t,{&n,1}); // copies n before the next write
                    v.emit_at(t,static_cast<std::uint32_t>(n));
                }
            });
            sim.declare_window(20,[](const BoundaryView&,Tick end) {
                return WindowHint{end,WindowMode::consumer};
            });
        }
        sim.start();
    }
    void command() {
        constexpr std::array<std::uint32_t,1> reset{500};
        const std::array<Command,1> commands{{{{151,0,1,0,8},reset}}};
        ensure(sim.submit(commands));
    }
};

int main() try {
    Host reference(false,1),first(true,4),resumed(true,1);
    reference.command();
    first.command();
    std::uint64_t commits=0,events=0;
    WindowResult result;
    result.events.reserve(2*Runtime::max_window);
    auto advance=[&](Runtime& next,Tick until) {
        while (next.now()<until) {
            const auto t=next.now();
            next.advance_window_into(result,until-t);
            ensure(result.first==t && result.end()==next.now());
            ensure(result.steps && result.events.size()==2*result.steps);
            if (t==97) ensure(next.now()==151 && result.cut==WindowCut::command);
            if (t==151) ensure(result.steps==1 && result.cut==WindowCut::command);
            for (Tick i=0;i<result.steps;++i) {
                ensure(reference.sim.step());
                const auto batch=reference.sim.events();
                ensure(std::ranges::equal(batch,result.events_at(t+i)));
            }
            ensure(next.events()==reference.sim.events());
            ensure(next.freeze().bytes()==reference.sim.freeze().bytes());
            events+=result.events.size();
            ++commits;
        }
    };
    advance(first.sim,97);
    resumed.sim.restore(first.sim.freeze()); // includes the pending command
    advance(resumed.sim,513);
    ensure(first.sim.stats().windows.ranges==1 && resumed.sim.stats().windows.singles==1);
    ensure(events==1026 && commits==5);
    std::cout<<"boundary="<<resumed.sim.now()<<" commits="<<commits<<" events="<<events
             <<" checkpoint=97 reset=151 byte_equal=1 result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
