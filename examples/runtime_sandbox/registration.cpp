// Minimal, independently runnable registration example. Core is sufficient.
#include <meridian/runtime.hpp>
#include <meridian/periodic_meters.hpp>
#include <meridian/renewal_wheel.hpp>
#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
using namespace meridian;
using Number=std::uint64_t;
using Id=std::uint32_t;
void require(bool ok) { if (!ok) throw std::logic_error("registration contract failed"); }

void number(Runtime& world,Id id) {
    world.resource(id,Number{},1,
        [](Number x,ArchiveWriter& out,Id& tag) {
            out.begin({tag++,1,8});
            out.integer(x);
            out.end();
        },
        [](ArchiveReader& in,Id& tag,Id revision) {
            if (revision!=1 || in.expect(tag++).bytes!=8) throw ArchiveError("bad number");
            const auto x=in.integer<Number>();
            in.end();
            return x;
        });
}

void configure(Runtime& w,bool reverse) {
    number(w,1);
    number(w,2);
    auto input=[&] {
        w.system({20,{},{1},{},{10},Trigger::on(1)},[](const StepView& v) {
            for (auto cmd:v.commands()) if (cmd.event.payload==1)
                v.write<Number>(1)+=cmd.arguments.front();
            v.emit(1);
        });
    };
    auto integrate=[&] {
        w.system({10,{},{1}},[](const StepView& v) {
            v.write<Number>(1)*=2;
            v.emit(2);
        });
    };
    if (reverse) {integrate();input();}
    else {input();integrate();}
    w.system({30,{},{2},{},{},Trigger::every(2),Partition::independent},[](const StepView& v) {
        if (v.tick()%6==0) std::this_thread::yield();
        v.write<Number>(2)+=v.sample(123);
        v.emit(3);
    });
    w.start();
}

struct Cycle {
    Id rate=3;
    bool operator==(const Cycle&) const=default;
    std::optional<MeterCycle> operator()(Id id) const noexcept {
        if (id!=1) return {};
        return MeterCycle{4,rate,2};
    }
};
void primitives() {
    RenewalWheel<5> q(17,3);
    require(q.push(2,17) && q.push(0,17) && !q.push(2,18) && !q.push(1,23));
    require(std::ranges::equal(q.due(),std::array{0,2}));
    require(!q.renew(std::array<Renewal,2>{{{22},{23}}}) && q.now()==17);
    require(q.renew(std::array<Renewal,2>{{{19},{18}}}));
    RenewalWheel<5> other(q.now(),3);
    q.each([&](Id id,Tick at){require(other.push(id,at));});
    require(std::ranges::equal(q.due(),other.due()) && q.due()[0]==2);
    RenewalWheel<5> last(UINT64_MAX-1,2);
    require(!last.push(1,UINT64_MAX) && last.renew({}) && !last.renew({}));

    const std::array<Meter,3> rows{{{0,4,1},{0,10,3},{4,0,-1}}};
    PeriodicMeters<4,Cycle> meters;
    meters.install(Meters(rows));
    require(!meters.activate({0}) && !meters.activate({4}) && !meters.activate({65536}));
    require(meters.activate({}) && meters.fixed(1) && !meters.fixed(2));
    const auto saved=meters.freeze();
    for (Tick t=1;t<4;++t) require(meters.advance(t).empty());
    auto hits=meters.advance(4);
    require(hits.size()==3 && hits[1].unused==2 && meters.at(1)==rows[1]);
    require(meters.advance(5).empty());
    require(!meters.apply(std::array<MeterEdit,1>{{{1,{},rows[1]}}}) && meters.recurring());
    require(meters.apply(std::array<MeterEdit,1>{{{1,meters.at(1),{3,3,0}}}}));
    require(!meters.recurring() && meters.at(1).rate==0 && meters.interrupted_rules()==1);
    require(std::ranges::equal(saved.snapshot().rows,rows));
    const auto old=saved.snapshot();
    meters.install(Meters(old.rows,old.now));
    require(meters.activate({}) && meters.due(1)==4);
    meters.install(Meters({},UINT64_MAX-1));
    require(!meters.activate({}));
}
}

int main() {
    primitives();
    Runtime a({17,9}),b({17,9,4,2});
    configure(a,true);
    configure(b,false);
    const Id quantity=3;
    const std::array<Command,1> input{{{{1,0,0,0,1},{&quantity,1}}}};
    require(a.submit(input) && b.submit(input));
    for (int i=0;i<10;++i) {
        require(a.step() && b.step() && a.events()==b.events());
        require(a.freeze().bytes()==b.freeze().bytes());
    }
    a.inspect<Number>(1,[](Number n){require(n==3*512);});
    require(b.stats().joins==10);
    std::cout<<"steps=10 serial_and_parallel_equal=1 result=PASS\n";
}
