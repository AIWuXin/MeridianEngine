#include "check.hpp"
#include <meridian/local_transit.hpp>
#include <algorithm>
#include <array>
#include <iostream>
#include <random>

namespace {
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
struct Compare {
    U64 steps=0,records=0,admissions=0,arrivals=0,transfers=0;
    void equal(const Transit& full,const LocalTransit& small) {
        auto a=full.counts(),b=small.counts();
        CHECK(a.pending==b.pending && a.queued==b.queued &&
              a.moving==b.moving && a.blocked==b.blocked);
        CHECK(full.now()==small.now() && full.next_action()==small.next_action());
        auto copy=full.snapshot();
        CHECK(copy==small.snapshot());
        for (U32 i=0;i<copy.links.size();++i) CHECK(small.queue_size(i)==full.queue_size(i));
        for (auto& trip:copy.journeys) CHECK(small.find(trip.request.id)==trip);
        CHECK(!small.find(UINT64_MAX));
        records+=copy.journeys.size();
    }
    void transfer(Transit& full,LocalTransit& small,bool reversed) {
        auto f=full.snapshot(),s=small.snapshot();
        if (reversed) {
            std::reverse(f.journeys.begin(),f.journeys.end());
            std::reverse(s.journeys.begin(),s.journeys.end());
        }
        CHECK(small.restore(f) && full.restore(std::move(s)));
        equal(full,small);
        ++transfers;
    }
    void advance(Transit& full,LocalTransit& small,bool log=true) {
        std::vector<Admission> aa,ab;
        auto a=full.step(UINT32_MAX,log?&aa:nullptr);
        auto b=small.step(log?&ab:nullptr);
        CHECK(aa==ab && std::ranges::equal(a,b));
        ++steps;
        admissions+=aa.size();
        arrivals+=a.size();
        equal(full,small);
    }
};

void edits(Compare& c) {
    // Equal total cost from node 0. Cheapest first edge by original id
    // is 0, even though the alternate is shorter in physical time.
    std::vector<Link> edges{{0,1,{2,1}},{0,2,{1,1,1,1}},{1,3,{1,1}},{2,3,{1,1}}};
    Transit full(4,edges);
    LocalTransit small(4,edges,16);
    for (auto id:{4u,3u,5u,1u}) {
        Request r{id,0,3,UINT32_MAX,id==5?0u:1u};
        CHECK(full.submit(r) && small.submit(r));
    }
    c.transfer(full,small,true);
    c.advance(full,small);
    CHECK(small.queue_size(0)==3 && small.find(5)->link==0 && small.find(5)->due==2);
    full.change(0,{47,0}); small.change(0,{47,0});
    CHECK(small.counts().pending==3 && small.next_action()==1);
    c.transfer(full,small,true);
    c.advance(full,small);
    CHECK(small.find(1)->entered==1 && small.find(1)->link==1);
    full.change(1,{1,1,1,200}); small.change(1,{1,1,1,200});
    CHECK(small.find(3)->link==1);
    c.advance(full,small);
    CHECK(small.find(3)->entered==2 && small.find(3)->waited==2);
    full.change(1,{1,1,0,0}); small.change(1,{1,1,0,0});
    c.advance(full,small);
    CHECK(small.counts().blocked==1);
    c.transfer(full,small,false);
    for (U32 i=0;i<3;++i) c.advance(full,small);
    CHECK(small.next_action()==UINT64_MAX && small.counts().total()==1);
    CHECK(full.skip_to(100) && small.skip_to(100));
    full.change(0,{1,1}); small.change(0,{1,1});
    CHECK(!small.skip_to(101));
    c.advance(full,small);
    CHECK(small.find(4)->waited==100);
    c.advance(full,small);
    c.advance(full,small);
    CHECK(!small.counts().total());
}

void random_inputs(Compare& c) {
    std::mt19937 random(81397);
    auto draw=[&](U32 n){return static_cast<U32>(random())%n;};
    constexpr std::array<U32,5> masks{UINT32_MAX,1,2,3,7};
    for (U32 trial=0;trial<48;++trial) {
        auto n=3+draw(18),m=6+draw(70);
        auto mask=masks[trial%masks.size()];
        auto passage=[&](){
            auto length=draw(11)?1+draw(9):63u;
            auto penalty=draw(15)?draw(8):UINT32_MAX-length;
            return Passage{length,draw(7),draw(8),penalty};
        };
        std::vector<Link> roads;
        Timetable services;
        for (U32 e=0;e<m;++e) {
            roads.push_back({draw(n),draw(n),passage()});
            if (!draw(5)) services.lines.push_back({e,5+draw(21),{0,2,4}});
        }
        Transit full(n,roads);
        full.set_timetable(services);
        LocalTransit small(n,roads,160,services,mask);
        const auto initial=(U64{1}<<38)+draw(1000);
        CHECK(full.skip_to(initial) && small.skip_to(initial));
        for (U32 t=0;t<240;++t) {
            if (t%3==0) {
                const auto id=draw(m);
                auto p=passage();
                full.change(id,p);small.change(id,p);
            }
            std::vector<Request> fresh;
            for (U32 k=0;k<6;++k) {
                auto id=draw(160);
                if (full.find(id)) continue;
                Request r{id,draw(n),draw(n),mask,draw(6)?draw(3):65535u};
                CHECK(full.submit(r));
                fresh.push_back(r);
            }
            for (auto it=fresh.rbegin();it!=fresh.rend();++it) CHECK(small.submit(*it));
            if (!(t%61)) c.transfer(full,small,true);
            c.advance(full,small,t%5!=1);
            if (t%41==3) c.transfer(full,small,false);
            if (t%17==0) {
                const auto next=std::min(small.now()+7,small.next_action());
                CHECK(full.skip_to(next) && small.skip_to(next));
            }
        }
    }
}

void bounds(Compare& c) {
    std::vector<Link> links(255,Link{0,0,{1,1}});
    links.back()={254,0,{63,UINT32_MAX,1,UINT32_MAX-63}};
    Transit full(255,links);
    LocalTransit small(255,links,65535);
    CHECK(small.payload_bytes()>=65535*32);
    CHECK(!small.submit({65535,254,0}) && !small.submit({0,255,0}));
    CHECK(!small.submit({0,0,0,1}) && !small.submit({0,0,0,UINT32_MAX,65536}));
    CHECK(!small.submit({0,0,0,UINT32_MAX,0,2}));
    for (U32 i=65535;i-- >0;) {
        Request r{i,254,0,UINT32_MAX,65535};
        CHECK(small.submit(r) && full.submit(r));
    }
    CHECK(!small.submit({0,0,1}) && small.counts().pending==65535);
    c.advance(full,small);
    CHECK(small.next_action()==63 && !small.skip_to(64));
    CHECK(full.skip_to(63) && small.skip_to(63));
    c.transfer(full,small,true);
    c.advance(full,small);
    CHECK(!small.counts().total());
    const auto last=UINT64_MAX-UINT32_MAX;
    CHECK(small.skip_to(last) && full.skip_to(last));
    CHECK(!small.skip_to(last-1));
    CHECK(small.submit({4,254,0}) && full.submit({4,254,0}));
    c.advance(full,small);
    CHECK(small.next_action()==last+63);
    THROWS_AS(std::overflow_error,small.step());

    LocalTransit blocked(2,{},9);
    CHECK(blocked.submit({1,0,1}));
    blocked.step();
    CHECK(blocked.skip_to(UINT32_MAX));
    CHECK(!blocked.skip_to(U64{UINT32_MAX}+1));
    THROWS_AS(std::overflow_error,blocked.step());
    CHECK(full.restore(blocked.snapshot()));
    CHECK(full.skip_to((U64{1}<<36)+3));
    CHECK(!blocked.restore(full.snapshot()));

    LocalTransit gated(2,{{0,1,{1,1}}},8,{{{0,UINT32_MAX,{1}}}});
    CHECK(gated.skip_to(last-100));
    CHECK(gated.submit({3,0,1}));
    CHECK(gated.step().empty());
    CHECK(gated.next_action()==last+1);
}

void invalid() {
    THROWS_AS(std::invalid_argument,LocalTransit(0,{},1));
    THROWS_AS(std::invalid_argument,LocalTransit(256,{},1));
    THROWS_AS(std::invalid_argument,LocalTransit(1,{},0));
    THROWS_AS(std::invalid_argument,LocalTransit(1,{},65536));
    THROWS_AS(std::invalid_argument,LocalTransit(2,{{0,1,{64,1}}},1));
    THROWS_AS(std::invalid_argument,LocalTransit(2,{{0,1,{1,1}}},1,{{{0,1,{0}}},ServiceRouting::earliest}));
    LocalTransit x(2,{{0,1,{1,1}}},2);
    CHECK(x.submit({0,0,1}) && x.submit({1,0,1}));
    x.step();
    const auto initial=x.snapshot();
    auto bad=[&](auto mutate){
        auto state=initial;
        mutate(state);
        CHECK(!x.restore(state));
        CHECK(x.snapshot()==initial);
    };
    bad([](auto& s){s.links[0].from=3;});
    bad([](auto& s){s.links[0].passage.ticks=64;});
    bad([](auto& s){s.links[0].passage.capacity=0;});
    bad([](auto& s){s.timetable.lines={{0,1,{1}}};});
    bad([](auto& s){s.journeys[0].due=64;});
    bad([](auto& s){s.journeys[0].entered=1;});
    bad([](auto& s){s.journeys[0].request.priority=65536;});
    bad([](auto& s){s.journeys[0].request.id=2;});
    bad([](auto& s){s.journeys[0].request.id=1;});
    bad([](auto& s){s.journeys[0].request.units=2;});
    THROWS_AS(std::invalid_argument,x.change(0,{1,1,1,UINT32_MAX}));
    THROWS_AS(std::out_of_range,x.change(1,{1,1}));
    THROWS_AS(std::out_of_range,x.queue_size(1));
    CHECK(x.snapshot()==initial);
}
} // namespace

int main() {
    Compare counts;
    edits(counts);
    random_inputs(counts);
    bounds(counts);
    invalid();
    std::cout<<"steps="<<counts.steps<<" compared="<<counts.records
             <<" admissions="<<counts.admissions<<" arrivals="<<counts.arrivals
             <<" transfers="<<counts.transfers<<" result=PASS\n";
}
