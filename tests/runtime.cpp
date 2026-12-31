#include "check.hpp"
#include <meridian/runtime.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <future>
#include <iostream>
#include <latch>
#include <sstream>
#include <thread>

namespace {
using namespace meridian;
using U=std::uint32_t;
using Value=std::uint64_t;

void account(Runtime& rt,U key,U revision=1) {
    rt.resource(key,Value{0},revision,
        [](Value v,ArchiveWriter& out,U& tag) {
            out.begin({tag++,1,8});
            out.integer(v);
            out.end();
        },[](ArchiveReader& in,U& tag,U rev) {
            if (rev>2 || in.expect(tag++).bytes!=8) throw ArchiveError("bad counter");
            const auto n=in.integer<Value>();
            in.end();
            return n;
        });
}
Value value(const Runtime& rt,U key) {
    Value result=0;
    rt.inspect<Value>(key,[&](auto v){result=v;});
    return result;
}
template<class F> void diagnostic(F test,std::string_view text) {
    try {test();CHECK(false);}
    catch (const std::invalid_argument& e) {CHECK(std::string_view(e.what()).find(text)!=std::string::npos);}
}
void rejection() {
    auto empty=[](const StepView&){};
    THROWS_AS(std::invalid_argument,Runtime(RuntimeConfig{0,0,1,1}));
    Runtime a;
    a.system({10,{}, {},{20}},empty);
    diagnostic([&]{a.system({10},empty);},"10");
    diagnostic([&]{a.start();},"dependency 20");
    a.system({20,{}, {},{30}},empty);
    a.system({30,{}, {},{10}},empty);
    diagnostic([&]{a.start();},"10 -> 30 -> 20 -> 10");
    Runtime b;
    b.system({7,{42}},empty);
    diagnostic([&]{b.start();},"resource 42");
    account(b,42);
    diagnostic([&]{account(b,42);},"42");
    THROWS_AS(std::invalid_argument,b.channel(100));
    THROWS_AS(std::invalid_argument,b.system({3,{},{},{},{},Trigger::every(2,2)},empty));
    b.start();
    THROWS_AS(std::logic_error,b.system({8},empty));
    THROWS_AS(std::logic_error,b.start());
    THROWS_AS(std::logic_error,b.inspect<int>(42,[](int){}));
    THROWS_AS(std::logic_error,b.resume_external(11));
}
void graph(Runtime& w,bool reverse,U revision=1) {
    account(w,1,revision);
    account(w,2);
    auto first=[&] {
        w.system({30,{2},{1},{20}},[](const StepView& v){
            v.write<Value>(1)+=v.read<Value>(2);
            v.emit(30);
        });
        w.system({10,{}, {1},{},{30},Trigger::every(3,1)},[](const StepView& v){
            v.write<Value>(1)+=v.sample(777);
            v.emit(10);
        });
    };
    auto second=[&] {
        w.system({20,{}, {2},{},{},Trigger::on(41)},[](const StepView& v){
            for (auto c:v.commands()) if (c.event.payload==41) {
                v.write<Value>(2)=v.read<Value>(2)*10+c.arguments.front();
                v.emit(c.arguments.front());
            }
        });
        w.system({40,{}, {},{},{},{},Partition::independent},[](const StepView& v){
            if (v.tick()%3==0) std::this_thread::yield();
            v.emit(40);
        });
    };
    if (reverse) {second();first();}
    else {first();second();}
    w.start();
}
void equivalence() {
    Runtime serial({93,777}),multi({93,777,8,6,true});
    graph(serial,true);
    graph(multi,false);
    std::array<U,3> args{7,8,5};
    const std::array<Command,3> input{{
        {{4,1,0,1,41},{args.data(),1}},{{1,1,1,0,41},{args.data()+1,1}},{{4,0,1,0,41},{args.data()+2,1}}
    }};
    CHECK(serial.submit(input) && multi.submit(input));
    CHECK(!serial.submit(input));
    args.fill(0);
    multi.pause();
    CHECK(multi.advance(3)==0 && !multi.now());
    for (U i=0;i<3;++i) {
        CHECK(serial.step() && multi.step());
        CHECK(serial.events()==multi.events());
        CHECK(serial.freeze().bytes()==multi.freeze().bytes());
    }
    const auto before=serial.freeze();
    Runtime verified({44,777,4,1});
    bool veto=true;
    auto verify=[&](const BoundaryView& candidate) {
        CHECK(candidate.tick()==3 && candidate.seed()==93);
        CHECK(candidate.read<Value>(1)==value(serial,1) && candidate.read<Value>(2)==8);
        CHECK(std::ranges::equal(candidate.events(),serial.events()));
        U count=0;
        candidate.pending([&](const Command& c) {
            CHECK(c.event.tick==4 && c.arguments.size()==1 && c.arguments.front()==(count?7u:5u));
            ++count;
        });
        CHECK(count==2);
        THROWS_AS(std::logic_error,verified.freeze());
        if (veto) throw ArchiveError("cross-resource validation");
    };
    verified.check_restore(verify);
    THROWS_AS(std::invalid_argument,verified.check_restore(verify));
    THROWS_AS(std::invalid_argument,verified.channel(1));
    graph(verified,false);
    THROWS_AS(std::logic_error,verified.check_restore(verify));
    const auto good=verified.freeze();
    THROWS_AS(ArchiveError,verified.restore(before));
    CHECK(verified.freeze().bytes()==good.bytes() && verified.step());
    veto=false;
    verified.restore(before);
    verified.inspect(verify);
    CHECK(verified.freeze().bytes()==before.bytes());
    std::array<Command,2> bad{{{{6,0,0,0,0}},{{1,0,0,0,1}}}};
    CHECK(!serial.submit(bad));
    bad[1].event.tick=6;
    CHECK(!serial.submit(bad));
    CHECK(serial.freeze().bytes()==before.bytes());
    auto background=std::async(std::launch::async,[before]{
        WriteOptions options;
        options.packing=ArchivePacking::compact;
        return before.save("runtime-check.bin",options);
    });
    multi.pause(false);
    CHECK(serial.advance(25)==25);
    for (auto steps:{8,0,10,7}) CHECK(multi.advance(static_cast<U>(steps))==static_cast<U>(steps));
    CHECK(value(serial,2)==857 && multi.freeze().bytes()==serial.freeze().bytes());
    CHECK(background.get()==before.identity());
    Runtime restored({0,777,4,2});
    graph(restored,true);
    {
        ArchiveInput file("runtime-check.bin");
        restored.restore(file);
    }
    std::filesystem::remove("runtime-check.bin");
    CHECK(restored.freeze().bytes()==before.bytes() && restored.advance(25)==25);
    CHECK(restored.freeze().bytes()==serial.freeze().bytes());
    Runtime newer({0,777,4});
    graph(newer,false,2);
    newer.restore(before);
    CHECK(newer.advance(25)==25 && value(newer,1)==value(serial,1));
    THROWS_AS(ArchiveError,serial.restore(newer.freeze()));
    Runtime wrong({0,778});
    graph(wrong,true);
    THROWS_AS(ArchiveError,wrong.restore(before));
    auto trunc=before.bytes();
    trunc.pop_back();
    std::istringstream broken(trunc,std::ios::binary);
    THROWS_AS(ArchiveError,serial.restore(broken));
    CHECK(serial.freeze().bytes()==multi.freeze().bytes());
    const auto stats=multi.stats();
    CHECK(stats.primary_lanes==2 && stats.independent_lanes==6 && stats.joins==28);
    CHECK(stats.systems[1].calls==2 && stats.systems[3].calls==28 && stats.fallback.empty());
    CHECK(serial.stats().fallback_steps==28);
    multi.request_stop();
    CHECK(!multi.step() && multi.advance(99)==0 && multi.now()==28);
    multi.restore(before);
    CHECK(multi.step());
}
void overlap() {
    std::latch both(2);
    std::array<std::thread::id,2> threads;
    Runtime w({1,2,4,2});
    account(w,1);account(w,2);
    for (U i=0;i<2;++i) w.system({i+1,{},{i+1},{},{},{},i?Partition::independent:Partition::primary},
        [&,i](const StepView& v) {
            threads[i]=std::this_thread::get_id();
            both.arrive_and_wait();
            auto& count=v.write<Value>(i+1);
            std::array<U,33> nums{};
            v.workers().run(33,5,[&](U,Range r) {
                for (auto j=r.begin;j<r.end;++j) nums[j]=1;
            });
            for (auto n:nums) count+=n;
        });
    w.start();
    CHECK(w.step() && threads[0]!=threads[1] && value(w,1)==33 && value(w,2)==33);
    Runtime conflict({1,2,4,2});
    account(conflict,3);
    conflict.system({22,{},{3},{},{},{},Partition::independent},[](const StepView& v){v.write<Value>(3)*=2;});
    conflict.system({11,{},{3}},[](const StepView& v){v.write<Value>(3)+=1;});
    conflict.start();
    CHECK(conflict.advance(2)==2 && value(conflict,3)==6);
    CHECK(conflict.stats().fallback.find("resource 3 systems 11 and 22")!=std::string::npos);
    CHECK(conflict.stats().fallback_steps==2 && !conflict.stats().joins);
}
void lifecycle() {
    StepView stale;
    for (int i=0;i<25;++i) {
        Runtime w({0,1,2,1});
        account(w,1);account(w,2);
        bool fail=true;
        std::atomic<bool> joined=false;
        w.system({2,{}, {1}},[&](const StepView& v){
            CHECK(!stale.valid());
            stale=v;
            THROWS_AS(std::logic_error,w.step());
            THROWS_AS(std::logic_error,w.freeze());
            THROWS_AS(std::logic_error,v.write<Value>(2));
            THROWS_AS(std::logic_error,v.read<U>(1));
            ++v.write<Value>(1);
            if (fail) throw std::runtime_error("second");
        });
        w.system({1,{2},{},{},{},{},Partition::independent},[&](const StepView& v){
            THROWS_AS(std::logic_error,v.write<Value>(2));
            joined=true;
            if (fail) throw std::runtime_error("first");
        });
        w.start();
        auto saved=w.freeze();
        try {static_cast<void>(w.step());CHECK(false);}
        catch (const std::runtime_error& e) {CHECK(std::string_view(e.what())=="first");}
        CHECK(joined && !w.now() && !stale.valid());
        THROWS_AS(std::logic_error,w.step());
        THROWS_AS(std::logic_error,w.events());
        THROWS_AS(std::logic_error,w.freeze());
        THROWS_AS(std::logic_error,stale.tick());
        w.restore(saved);
        fail=false;
        CHECK(w.advance(3)==3 && value(w,1)==3);
    }
    CHECK(!stale.valid());
    THROWS_AS(std::logic_error,stale.seed());
    Runtime end({1,2,1,0,false,UINT64_MAX-1});
    end.system({3},[](const StepView&){});
    end.start();
    CHECK(end.step() && end.now()==UINT64_MAX);
    THROWS_AS(std::overflow_error,end.step());
    CHECK(end.freeze().identity().info.tick==UINT64_MAX);
}
}
int main() {
    rejection();
    equivalence();
    overlap();
    lifecycle();
    std::cout<<"runtime barriers=25 schedules=3 stable=1 overlap=1 invalid_views=0 result=PASS\n";
}
