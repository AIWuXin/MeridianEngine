#include "check.hpp"
#include <meridian/runtime.hpp>
#include <meridian/window_stream.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <future>
#include <iostream>
#include <latch>
#include <stdexcept>
#include <thread>

namespace {
using namespace meridian;
using Id=std::uint32_t;
using Value=std::uint64_t;

void counter(Runtime& rt,Id key) {
    rt.resource(key,Value{},1,
        [](Value x,ArchiveWriter& out,Id& tag) {
            out.begin({tag++,1,8});
            out.integer(x);
            out.end();
        },[](ArchiveReader& in,Id& tag,Id rev) {
            if (rev!=1 || in.expect(tag++).bytes!=8) throw ArchiveError("counter");
            const auto x=in.integer<Value>();
            in.end();
            return x;
        });
}
void ordered(Runtime& sim,Id id) {
    sim.declare_window(id,[](const BoundaryView&,Tick end){return WindowHint{end};});
}

// The reference dispatches ordinary StepViews. The bulk implementation has
// independent control flow and emits at absolute ticks, including silent tails.
void make(Runtime& sim,Id lanes,Tick period,bool fast,bool omit=false) {
    counter(sim,1);
    counter(sim,2);
    counter(sim,3);
    sim.system({1,{},{1}},[period](const StepView& v) {
        if (period && v.tick()%period==0) {
            auto& x=v.write<Value>(1);
            x+=v.sample(19);
            v.emit(static_cast<Id>(x));
        }
    });
    sim.system({2,{},{2},{},{},{},lanes>1?Partition::independent:Partition::primary},[](const StepView& v) {
        auto& count=v.write<Value>(2);
        for (auto c:v.commands()) count+=c.event.payload;
        count^=v.sample(12,2);
        if (v.tick()%3!=1) {
            v.emit(static_cast<Id>(count));
            v.emit(static_cast<Id>(count>>32));
        }
    });
    sim.system({3,{1},{3},{1},{},Trigger::every(5,2)},[](const StepView& v) {
        auto& z=v.write<Value>(3);
        z+=v.read<Value>(1);
        v.emit(static_cast<Id>(z));
    });
    if (fast) {
        // The other task only reads this subject. It can consume a stable
        // value throughout a declared silent prefix.
        sim.declare_window(1,[period](const BoundaryView& v,Tick end) {
            const Tick at=v.tick();
            if (period) end=std::min(end,at+(period-at%period)%period);
            return WindowHint{end,WindowMode::idle};
        });
        sim.declare_window(2,[](const BoundaryView&,Tick end) {
            return WindowHint{end,WindowMode::batch};
        },[omit](const StepView& view) {
            CHECK(view.commands().empty());
            auto& count=view.write<Value>(2);
            for (auto t=view.tick();t<view.end();++t) {
                count^=view.sample_at(t,12,2);
                if ((t+2)%3!=0) {
                    view.emit_at(t,static_cast<Id>(count));
                    if (!omit) view.emit_at(t,static_cast<Id>(count>>32));
                }
                if ((t&15)==7) std::this_thread::yield();
            }
        });
        ordered(sim,3);
    }
    sim.start();
}
void inputs(Runtime& sim) {
    std::array<Command,6> batch{{
        {{0,0,0,0,41}},{{7,4,9,2,19}},{{7,4,1,0,11}},
        {{18,1,3,1,33}},{{19,1,3,1,34}},{{37,1,3,1,35}}
    }};
    CHECK(sim.submit(batch));
    CHECK(!sim.submit(batch));
}
std::vector<Event> reference(Runtime& ref,Tick n) {
    std::vector<Event> all;
    for (Tick i=0;i<n;++i) {
        CHECK(ref.step());
        auto out=ref.events();
        all.insert(all.end(),out.begin(),out.end());
    }
    return all;
}
void compare(Runtime& sim,Runtime& ref,Tick end,Tick period,bool observe=false) {
    while (sim.now()<end) {
        auto old=sim.now();
        const auto asked=std::min(end-old,1+draw(21,old,period,0)%83);
        auto result=sim.advance_window(asked,observe);
        CHECK(result.steps && result.steps<=asked && (!observe || result.steps==1));
        CHECK(sim.now()==old+result.steps);
        auto all=reference(ref,result.steps);
        CHECK(all==result.events && sim.events()==ref.events());
        CHECK(sim.freeze().bytes()==ref.freeze().bytes());
    }
}
void endpoints() {
    for (const auto seed:{1u,217u,464384013u}) for (const Tick period:{0u,3u,11u,47u}) {
        // Each request starts from the same complete state. Boundaries 7,
        // 18 and 19 bracket inputs and simultaneous decisions.
        for (Tick end=0;end<=40;++end) {
            Runtime ref({seed,1,1,0}),sim({seed,1,1,0});
            make(ref,1,period,false);
            make(sim,1,period,true);
            inputs(sim);
            inputs(ref);
            while (sim.now()<end) {
                const auto stop=sim.advance_window(end-sim.now());
                CHECK(stop.steps && sim.now()<=end);
                CHECK(reference(ref,stop.steps)==stop.events);
                CHECK(sim.events()==ref.events());
            }
            CHECK(sim.freeze().bytes()==ref.freeze().bytes());
        }
    }
    for (const Id lanes:{1u,4u,8u}) for (const auto period:{0u,1u,5u,97u}) {
        Runtime ref({32,1,1,0});
        Runtime sim({32,1,lanes,lanes/2,true});
        make(ref,1,period,false);
        make(sim,lanes,period,true);
        inputs(sim);
        inputs(ref);
        compare(sim,ref,18,period);
        const auto image=sim.freeze();
        Runtime resumed({32,1,1,0});
        make(resumed,1,period,true);
        resumed.restore(image);
        // Step 18 has not consumed either of the two adjacent inputs.
        std::vector<Tick> pending;
        resumed.inspect([&](const BoundaryView& view){
            view.pending([&](const Command& cmd){pending.push_back(cmd.event.tick);});
        });
        CHECK((pending==std::vector<Tick>{18,19,37}));
        compare(sim,ref,827,period);
        CHECK(sim.stats().completed==827);
        if (period!=1) {
            CHECK(sim.stats().windows.ranges && sim.stats().windows.bulk_calls);
            CHECK(lanes==1 || sim.stats().joins<827);
        }
        CHECK(resumed.advance(827-18)==827-18);
        CHECK(resumed.freeze().bytes()==ref.freeze().bytes());
        compare(sim,ref,877,period,true);
        auto before=sim.now();
        CHECK(!sim.advance_window(0).steps && sim.now()==before);
    }
}
void detect_missing() {
    Runtime ref,sim;
    make(ref,1,0,false);
    make(sim,1,0,true,true);
    const auto result=sim.advance_window(8);
    CHECK(result.steps==8);
    auto all=reference(ref,8);
    // Silent tail. Even canonical end-state bytes and final events agree.
    CHECK(sim.events()==ref.events() && sim.freeze().bytes()==ref.freeze().bytes());
    CHECK(all!=result.events && result.events.size()<all.size());
}
void reusable_result() {
    Runtime sim({7,13,1,0,false,11});
    bool fail=false;
    sim.system({1},[&](const StepView& v){
        if (v.tick()%2==1) {v.emit(1);v.emit(2);}
        if (fail) throw std::range_error("abort");
    });
    sim.system({9},[](const StepView& v){if (v.tick()%4==1) v.emit(3);});
    ordered(sim,1);
    sim.declare_window(9,[](const BoundaryView& view,Tick end) {
        return WindowHint{std::min(view.tick()+6,end),WindowMode::ordered,WindowCut::feedback};
    });
    sim.start();
    WindowResult out;
    out.events.reserve(64);
    const auto capacity=out.events.capacity();
    sim.advance_window_into(out,20);
    CHECK(out.first==11 && out.steps==6 && out.end()==sim.now());
    CHECK(out.limited_by==9 && out.cut==WindowCut::feedback);
    CHECK(out.events_at(11).size()==2 && out.events_at(12).empty() && out.events_at(16).empty());
    const auto both=out.events_at(13);
    CHECK(both.size()==3 && both[0].payload==1 && both[1].payload==2 && both[2].payload==3);
    THROWS_AS(std::out_of_range,out.events_at(10));
    THROWS_AS(std::out_of_range,out.events_at(out.end()));
    sim.advance_window_into(out,2,true);
    CHECK(out.first==17 && out.end()==18 && !out.limited_by && out.cut==WindowCut::observation);
    CHECK(out.events_at(17).size()==3 && out.events.capacity()==capacity);
    auto image=sim.freeze();
    sim.request_stop();
    sim.advance_window_into(out,7);
    CHECK(sim.stop_requested() && out.first==18 && !out.steps && out.events.empty());
    THROWS_AS(std::out_of_range,out.events_at(18));
    sim.restore(image);
    CHECK(!sim.stop_requested());
    sim.advance_window_into(out,2);
    CHECK(out.events.size()==2 && !out.limited_by && out.events.capacity()==capacity);
    fail=true;
    THROWS_AS(std::range_error,sim.advance_window_into(out,3));
    CHECK(!out.steps && out.first==20 && out.events.empty() && out.events.capacity()==capacity);
}
void guards() {
    auto nothing=[](const StepView&){};
    auto silent=[](const BoundaryView&,Tick b){return WindowHint{b,WindowMode::idle};};
    {
        Runtime sim;
        sim.system({1,{},{},{},{},Trigger::every(10,1)},nothing);
        sim.start();
        auto one=sim.advance_window(400);
        CHECK(one.steps==1 && one.cut==WindowCut::missing && one.limited_by==1);
        THROWS_AS(std::logic_error,sim.declare_window(1,silent));
    }
    {
        Runtime sim;
        sim.system({1},nothing);
        THROWS_AS(std::invalid_argument,sim.declare_window(2,silent));
        THROWS_AS(std::invalid_argument,sim.declare_window(1,{}));
        sim.declare_window(1,silent);
        THROWS_AS(std::invalid_argument,sim.declare_window(1,silent));
        sim.start();
        sim.pause();
        CHECK(!sim.advance_window(13).steps && sim.step() && sim.now()==1);
        sim.pause(false);
        const auto fast=sim.advance_window(UINT64_MAX);
        CHECK(fast.steps==Runtime::max_window && fast.cut==WindowCut::bound);
        auto one=sim.advance_window(45,true);
        CHECK(one.steps==1 && one.cut==WindowCut::observation);
        CHECK(sim.stats().systems.at(0).calls==2);
        sim.request_stop();
        CHECK(!sim.advance_window(16).steps && !sim.step());
    }
    {
        Runtime last({7,13,1,0,false,UINT64_MAX-8});
        last.system({1},nothing);
        last.declare_window(1,silent);
        last.start();
        const auto edge=last.advance_window(UINT64_MAX);
        CHECK(edge.steps==8 && edge.end()==UINT64_MAX && last.now()==edge.end());
        CHECK(edge.events_at(UINT64_MAX-1).empty());
        THROWS_AS(std::out_of_range,edge.events_at(UINT64_MAX));
        CHECK(!last.advance_window(0).steps);
        THROWS_AS(std::overflow_error,last.advance_window(1));
        CHECK(last.freeze().identity().info.tick==UINT64_MAX);
    }
    for (auto cut:{WindowCut::action,WindowCut::migration,WindowCut::feedback,WindowCut::external,
                   WindowCut::save,WindowCut::stale}) {
        Runtime sim({1,2,1,0,false,8});
        sim.system({1},nothing);
        sim.declare_window(1,[cut](const BoundaryView& v,Tick) {
            return WindowHint{cut==WindowCut::stale?v.tick()-1:v.tick(),WindowMode::idle,cut};
        });
        sim.start();
        auto result=sim.advance_window(99);
        CHECK(result.steps==1 && result.cut==cut && sim.now()==9);
        const auto stats=sim.stats().windows;
        CHECK(stats.cuts_for(cut)==1 && !window_cut_name(cut).empty());
        THROWS_AS(std::out_of_range,stats.cuts_for(WindowCut::count));
    }
    for (bool edge:{false,true}) {
        Runtime sim({10,12,4,2});
        counter(sim,1);
        sim.system({1,{},{1}},[](const StepView& v){++v.write<Value>(1);});
        SystemSpec spec{2,{},{},{},{},{},Partition::independent};
        if (edge) spec.after={1}; else spec.reads={1};
        sim.system(spec,nothing);
        ordered(sim,1);
        ordered(sim,2);
        sim.start();
        auto result=sim.advance_window(16);
        CHECK(result.steps==1 && result.cut==WindowCut::dependency && !sim.stats().joins);
        CHECK(sim.stats().fallback_steps==1);
    }
    {
        Runtime sim;
        counter(sim,1);
        sim.system({1,{},{1}},[](const StepView& v){++v.write<Value>(1);});
        sim.system({2,{1},{},{1}},[](const StepView& v){v.emit(static_cast<Id>(v.read<Value>(1)));});
        sim.declare_window(1,[](const BoundaryView&,Tick b) {
            return WindowHint{b,WindowMode::batch};
        },[](const StepView&){CHECK(false);});
        ordered(sim,2);
        sim.start();
        const auto r=sim.advance_window(9);
        CHECK(r.steps==1 && r.cut==WindowCut::dependency && r.events.front().payload==1);
    }
    {
        Runtime sim;
        sim.system({1},nothing);
        sim.declare_window(1,[](const BoundaryView&,Tick b){return WindowHint{b,WindowMode::batch};});
        sim.start();
        const auto r=sim.advance_window(9);
        CHECK(r.steps==1 && r.cut==WindowCut::missing);
    }
}
void worker_setup() {
    // Six owned threads span both executors and the secondary dispatcher.
    Runtime sim({81,2,7,3});
    counter(sim,1);
    counter(sim,2);
    sim.system({1,{},{1}},[](const StepView& v){++v.write<Value>(1);});
    sim.system({2,{},{2},{},{},{},Partition::independent},[](const StepView& v){++v.write<Value>(2);});
    const auto host=std::this_thread::get_id();
    std::array<std::thread::id,7> ids{};
    for (const Id fail:{1u,5u,4u}) {
        THROWS_AS(std::runtime_error,sim.start([&](Id lane) {
            CHECK(lane && lane<ids.size() && std::this_thread::get_id()!=host);
            if (lane==fail) throw std::runtime_error("setup");
        }));
        CHECK(sim.now()==0);
    }
    sim.start([&](Id lane) {
        CHECK(lane && lane<ids.size() && ids[lane]==std::thread::id{});
        ids[lane]=std::this_thread::get_id();
    });
    ids[0]=host;
    for (auto id:ids) CHECK(id!=std::thread::id{} && std::count(ids.begin(),ids.end(),id)==1);
    CHECK(sim.advance(40)==40 && sim.stats().joins==40);
    Executor serial(1,[](Id){CHECK(false);});
    THROWS_AS(std::runtime_error,Executor(4,[](Id){throw std::runtime_error("setup");}));
}
void lend_idle(WorkerLending lending) {
    Runtime sim({72,9,6,3,false,0,lending});
    counter(sim,1);
    counter(sim,2);
    std::latch running(1);
    bool fail=false;
    std::array<Id,251> scratch{};
    sim.system({1,{},{1}},[&](const StepView& v) {
        ++v.write<Value>(1);
        if (!v.tick()) running.wait();
    });
    ordered(sim,1);
    counter(sim,3);
    sim.system({3,{},{3}},[](const StepView& v) {
        CHECK(v.workers().lanes()==1);
        if (v.tick()%7==0) std::this_thread::yield();
        ++v.write<Value>(3);
    });
    sim.declare_window(3,[](const BoundaryView&,Tick end){return WindowHint{end,WindowMode::parallel};});
    sim.system({2,{},{2},{},{},{},Partition::independent},[](const StepView& v) {
        ++v.write<Value>(2);
    });
    sim.declare_window(2,[](const BoundaryView&,Tick end){return WindowHint{end,WindowMode::batch};},
        [&](const StepView& v) {
            auto& pool=v.workers();
            const auto t=v.tick();
            pool.run(251,1,[&](Id i,Range) {
                if (!i && !t) running.count_down();
                if (!t) std::this_thread::sleep_for(std::chrono::microseconds(5));
                if (fail && i==181) throw std::out_of_range("lane");
                ++scratch[i];
            });
            v.write<Value>(2)+=v.end()-t;
        });
    sim.start();
    for (Id n=0;n<100;++n) CHECK(sim.advance_window(20).steps==20);
    const auto w=sim.stats().windows;
    // Thread timing can prevent a loan. It cannot change ownership.
    CHECK(w.assisted_ranges<=100 && w.loans>=w.assisted_ranges && w.loans<=3*w.assisted_ranges);
    for (auto count:scratch) CHECK(count==100);
    auto archive=sim.freeze();
    fail=true;
    THROWS_AS(std::out_of_range,sim.advance_window(32));
    CHECK(sim.now()==2000);
    sim.restore(archive);
    fail=false;
    CHECK(sim.advance_window(8).steps==8);
    sim.inspect([](const BoundaryView& v){
        CHECK(v.read<Value>(1)==2008 && v.read<Value>(2)==2008 && v.read<Value>(3)==2008);
    });
}
void streams() {
    static_assert(window_cut_name(WindowCut::request)=="request");
    static_assert(window_cut_name(WindowCut::feedback)=="feedback");
    static_assert(window_cut_name(static_cast<WindowCut>(UINT32_MAX))=="unknown");
    WindowStream<Value> buffer;
    THROWS_AS(std::logic_error,buffer.begin(StepView{}));
    THROWS_AS(std::logic_error,buffer.append(0));
    {
        Runtime extreme({1,1,1,0,false,UINT64_MAX-2});
        auto send=[&](const StepView& v) {
            buffer.begin(v);
            THROWS_AS(std::logic_error,buffer.append(UINT64_MAX-1));
            buffer.append(UINT64_MAX-2);
            buffer.append(UINT64_MAX-1);
            THROWS_AS(std::logic_error,buffer.append(UINT64_MAX));
        };
        extreme.system({1},send);
        extreme.declare_window(1,[](const BoundaryView&,Tick end){return WindowHint{end,WindowMode::batch};},send);
        extreme.start();
        CHECK(extreme.advance_window(2).steps==2);
    }
    for (Id i=0;i<2;++i) {
        // A fresh runtime may start at the same address and tick. A
        // restore can roll the same runtime back to that boundary too.
        Runtime repeated;
        bool publish=!i;
        counter(repeated,1);
        repeated.system({1,{},{1}},[&](const StepView& v) {
            if (publish) {
                buffer.begin(v);
                buffer.append(v.tick());
                THROWS_AS(std::logic_error,buffer.read(v)); // no self edge
            }
        });
        repeated.system({2,{1},{},{1}},[&](const StepView& v) {
            if (publish) CHECK(buffer.read(v).empty());
            else THROWS_AS(std::logic_error,buffer.read(v));
        });
        repeated.start();
        const auto start=repeated.freeze();
        CHECK(repeated.step());
        repeated.restore(start);
        publish=false;
        CHECK(repeated.step());
    }
    {
        Runtime sim;
        auto incomplete=[&](const StepView& v) {
            buffer.begin(v);
            // Even the completed prefix may not escape before the last slice.
            for (Tick at=v.tick();at+1<v.end();++at) buffer.append(at);
        };
        sim.system({1},incomplete);
        sim.system({2,{},{},{1}},[&](const StepView& v) {
            THROWS_AS(std::logic_error,buffer.read(v));
        });
        sim.declare_window(1,[](const BoundaryView&,Tick end) {
            return WindowHint{end,WindowMode::producer};
        },incomplete);
        sim.declare_window(2,[](const BoundaryView&,Tick end) {
            return WindowHint{end,WindowMode::consumer};
        });
        sim.start();
        CHECK(sim.step());
        CHECK(sim.advance_window(19).steps==19);
    }
    for (Id variant=0;variant<6;++variant) {
        // Missing consent, missing edge, shared write, feedback or
        // a reader preceding the writer all force a single ordinary tick.
        Runtime sim({17,23,4});
        counter(sim,1);
        counter(sim,2);
        SystemSpec producer{10,{},{1}},consumer{20,{1},{2},{10}};
        if (variant==2) consumer.after.clear();
        if (variant==3) consumer.writes.push_back(1);
        if (variant==4) producer.reads.push_back(2);
        if (variant==5) {consumer.after.clear();producer.after={20};}
        auto source=[&](const StepView& v) {
            auto& total=v.write<Value>(1);
            buffer.begin(v);
            for (auto t=v.tick();t<v.end();++t) {
                std::array<Value,2> records{t,t+7};
                if (t%3==0) buffer.append(t);
                else buffer.append(t,records);
                records.fill(UINT64_MAX);
                total+=t+1;
                v.emit_at(t,static_cast<Id>(t));
            }
            if (v.end()-v.tick()>1) THROWS_AS(std::logic_error,buffer.read(v));
        };
        sim.system(producer,source);
        bool ranged=false;
        sim.system(consumer,[&](const StepView& v) {
            if (variant==5) return;
            if (ranged) THROWS_AS(std::logic_error,v.read<Value>(1));
            else CHECK(v.read<Value>(1)==(v.tick()+1)*(v.tick()+2)/2);
            if (variant==2) {
                THROWS_AS(std::logic_error,buffer.read(v));
                return; // Ordinary resource read above still works.
            }
            const auto records=buffer.read(v);
            auto& value=v.write<Value>(2);
            if (!(v.tick()%3)) CHECK(records.empty());
            else {
                CHECK(records.size()==2 && records[0]==v.tick() && records[1]==v.tick()+7);
                value+=records[0]+records[1];
            }
            v.emit(static_cast<Id>(value));
        });
        // A third system with no declared edge cannot borrow a stream.
        sim.system({30,{},{},{20}},[&](const StepView& v) {
            THROWS_AS(std::logic_error,buffer.read(v));
        });
        sim.declare_window(30,[](const BoundaryView&,Tick end){
            return WindowHint{end,WindowMode::consumer};
        });
        sim.declare_window(10,[](const BoundaryView&,Tick end){
            return WindowHint{end,WindowMode::producer};
        },source);
        sim.declare_window(20,[variant](const BoundaryView&,Tick end){
            return WindowHint{end,variant==1?WindowMode::ordered:WindowMode::consumer};
        });
        sim.start();
        const auto origin=sim.freeze();
        ranged=!variant;
        const auto fast=sim.advance_window(91);
        ranged=false;
        if (variant) {
            CHECK(fast.steps==1 && fast.cut==WindowCut::dependency);
            CHECK(sim.stats().systems[0].bulk_calls==0);
            continue;
        }
        CHECK(fast.steps==91 && fast.events.size()==182);
        const auto info=sim.stats();
        CHECK(info.systems[0].calls==1 && info.systems[0].bulk_calls==1 && info.systems[0].batch_ticks==91);
        CHECK(info.systems[1].calls==91 && !info.systems[1].bulk_calls);
        const auto expected=sim.freeze();
        sim.restore(origin);
        std::vector<Event> events;
        for (int i=0;i<91;++i) {
            CHECK(sim.step());
            auto current=sim.events();
            events.insert(events.end(),current.begin(),current.end());
        }
        CHECK(events==fast.events && sim.freeze().bytes()==expected.bytes());
    }
}

void loaned_lanes() {
    for (Id n:{2u,4u,8u}) {
        Runtime sim({1,1,n});
        counter(sim,1);
        counter(sim,2);
        auto parallel=[](const BoundaryView&,Tick end){return WindowHint{end,WindowMode::parallel};};
        sim.system({1,{},{1}},[](const StepView& v) {
            CHECK(v.workers().lanes()==1);
            if (!(v.tick()%5)) std::this_thread::yield();
            ++v.write<Value>(1);
        });
        sim.declare_window(1,parallel);
        std::array<Id,37> marks{};
        bool fail=false;
        sim.system({2,{},{2}},[&](const StepView& v) {
            auto& pool=v.workers();
            CHECK(pool.lanes()==n);
            const auto tick=v.tick();
            pool.run(37,3,[&](Id i,Range r) {
                // The phase itself cannot start another phase.
                if (!i && !(tick%13))
                    THROWS_AS(std::logic_error,pool.run(1,1,[](Id,Range){}));
                if (fail && i==4 && tick==2014) throw std::domain_error("block");
                for (auto k=r.begin;k<r.end;++k) ++marks[k];
            });
            ++v.write<Value>(2);
        });
        ordered(sim,2);
        sim.start();
        for (int i=0;i<100;++i) CHECK(sim.advance_window(20).steps==20);
        for (auto item:marks) CHECK(item==2000);
        const auto archive=sim.freeze();
        fail=true;
        THROWS_AS(std::domain_error,sim.advance_window(20));
        CHECK(sim.now()==2000);
        fail=false;
        sim.restore(archive);
        CHECK(sim.advance_window(50).steps==50);
        sim.inspect([](const BoundaryView& v){
            CHECK(v.read<Value>(1)==2050 && v.read<Value>(2)==2050);
        });
    }
}

void strands() {
    auto isolated=[](const BoundaryView&,Tick end){return WindowHint{end,WindowMode::parallel};};
    for (const Id lanes:{1u,2u,4u,8u}) {
        Runtime sim({72,19,lanes,lanes>=4?2u:0u});
        for (Id k=1;k<=4;++k) counter(sim,k);
        std::array<StepView,4> retained;
        bool fail=false;
        auto record=[&](const StepView& v) {
            const auto id=v.system();
            retained[id-1]=v;
            auto& value=v.write<Value>(id);
            // Local work still goes through an executor, including when
            // the outer partition has lent a lane to another strand.
            v.workers().run(1,1,[&](Id,Range){value+=id;});
            v.emit(static_cast<Id>(value));
            if (fail && id==1 && v.tick()==26) throw std::runtime_error("later");
            if (fail && id==2 && v.tick()==24) throw std::range_error("first");
        };
        sim.system({1,{},{1}},record);
        sim.system({2,{},{2},{},{},Trigger::every(3)},record);
        sim.system({3,{},{3}},record);
        sim.system({4,{3},{4},{3}},[&](const StepView& v) {
            CHECK(v.read<Value>(3)==(v.tick()+1)*3);
            record(v);
        });
        sim.declare_window(1,isolated);
        sim.declare_window(2,isolated);
        ordered(sim,3);ordered(sim,4);
        sim.start();
        const auto result=sim.advance_window(20);
        const auto info=sim.stats();
        CHECK(info.windows.parallel_ranges==(lanes>1?1u:0u));
        CHECK(info.windows.parallel_ticks==(lanes>1?20u:0u));
        CHECK(info.systems[1].calls==7);
        auto archive=sim.freeze();
        fail=true;
        THROWS_AS(std::range_error,sim.advance_window(9));
        CHECK(sim.now()==20);
        for (auto& view:retained) CHECK(!view.valid());
        sim.restore(archive);
        fail=false;
        CHECK(sim.advance_window(13).steps==13);
        const auto after=sim.freeze();
        sim.restore(archive);
        for (Id i=0;i<13;++i) CHECK(sim.step());
        CHECK(after.bytes()==sim.freeze().bytes());
        CHECK(result.events.size()==67);
        for (std::size_t i=1;i<result.events.size();++i) {
            const auto& a=result.events[i-1];
            const auto& b=result.events[i];
            CHECK(a.tick<b.tick || (a.tick==b.tick && a.source<b.source));
        }
    }
    for (bool edge:{true,false}) {
        Runtime sim({3,4,4});
        counter(sim,1);
        sim.system({1,{},{1}},[](const StepView& v){++v.write<Value>(1);});
        SystemSpec dependent{2};
        if (edge) dependent.after={1};
        else dependent.reads={1};
        sim.system(dependent,[](const StepView&){});
        sim.declare_window(1,isolated);
        ordered(sim,2);
        sim.start();
        const auto r=sim.advance_window(10);
        CHECK(r.steps==1 && r.cut==WindowCut::dependency && sim.stats().windows.parallel_ticks==0);
    }
}
void interruption() {
    Runtime sim({1,2,4,2});
    counter(sim,1);
    counter(sim,2);
    StepView stale;
    std::latch entered(1),leave(1);
    sim.system({1,{},{1}},[](const StepView& v){++v.write<Value>(1);});
    ordered(sim,1);
    sim.system({2,{},{2},{},{},{},Partition::independent},[](const StepView& v){++v.write<Value>(2);});
    sim.declare_window(2,[](const BoundaryView&,Tick b){return WindowHint{b,WindowMode::batch};},
        [&](const StepView& view){
            stale=view;
            entered.count_down();
            leave.wait();
            view.write<Value>(2)+=view.end()-view.tick();
        });
    sim.start();
    auto handle=std::async(std::launch::async,[&]{return sim.advance_window(10000);});
    entered.wait();
    CHECK(!sim.now() && !stale.valid());
    THROWS_AS(std::logic_error,sim.freeze());
    THROWS_AS(std::logic_error,sim.submit({}));
    sim.request_stop();
    leave.count_down();
    const auto result=handle.get();
    CHECK(result.steps==Runtime::max_window && sim.now()==result.steps && !stale.valid());
    CHECK(!sim.advance_window(1).steps && !sim.advance(3));
    sim.inspect([&](const BoundaryView& boundary){
        CHECK(boundary.read<Value>(1)==result.steps && boundary.read<Value>(2)==result.steps);
    });
}
void failure() {
    bool fail=true;
    Runtime sim({1,1,4,2});
    counter(sim,1);
    counter(sim,2);
    sim.system({1,{},{1}},[](const StepView& v){++v.write<Value>(1);});
    ordered(sim,1);
    sim.system({2,{},{2},{},{},{},Partition::independent},[](const StepView& v){++v.write<Value>(2);});
    sim.declare_window(2,[](const BoundaryView&,Tick b){return WindowHint{b,WindowMode::batch};},
        [&](const StepView& view) {
            view.write<Value>(2)+=view.end()-view.tick();
            THROWS_AS(std::out_of_range,view.sample_at(view.end(),3));
            THROWS_AS(std::out_of_range,view.emit_at(view.end(),1));
            if (fail) {
                view.emit_at(view.tick()+1,11);
                view.emit_at(view.tick(),1);
            }
        });
    sim.start();
    auto archive=sim.freeze();
    THROWS_AS(std::out_of_range,sim.advance_window(8));
    CHECK(!sim.now());
    THROWS_AS(std::logic_error,sim.advance_window(8));
    THROWS_AS(std::logic_error,sim.events());
    fail=false;
    sim.restore(archive);
    CHECK(sim.advance_window(8).steps==8 && sim.now()==8);
}
}
int main() {
    endpoints();
    detect_missing();
    guards();
    reusable_result();
    strands();
    streams();
    worker_setup();
    lend_idle(WorkerLending::after_partition);
    lend_idle(WorkerLending::after_chain);
    loaned_lanes();
    interruption();
    failure();
    std::cout<<"window_endpoints=492 lanes=1,4,8 omitted_event_detected=1 result=PASS\n";
}
