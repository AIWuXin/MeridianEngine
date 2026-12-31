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

void pair_queues(Compare& c) {
    // Link 0 is cheap but has sparse service. Closing it sends older
    // passengers into a queue whose youngest member is already waiting.
    std::vector<Link> roads{{0,1,{1,1,1}},{0,1,{2,1,3}}};
    const Timetable table{{{0,10,{7}},{1,4,{2}}}};
    Transit full(2,roads);
    full.set_timetable(table);
    LocalTransit small(2,roads,128,table);
    small.prefer_two_queues(true);
    auto start=[&](U32 id,U32 priority) {
        Request request{id,0,1,UINT32_MAX,priority};
        CHECK(full.submit(request) && small.submit(request));
    };
    for (auto id:{6u,2u,5u,3u,1u}) start(id,id==5 || id==3?0u:1u);
    c.advance(full,small);
    CHECK(small.queue_size(0)==5 && small.next_action()==7);
    // Leave the first queue in place, switch future routes by price.
    full.change(0,{1,1,1,99});
    small.change(0,{1,1,1,99});
    start(0,1); start(4,0);
    c.advance(full,small);
    CHECK(small.queue_size(1)==2);
    full.change(0,{1,0}); small.change(0,{1,0});
    c.advance(full,small);
    CHECK(small.find(3)->entered==2 && small.queue_size(1)==6);
    c.transfer(full,small,true);
    c.advance(full,small);
    CHECK(small.next_action()==4);
    c.advance(full,small);
    // An unsupported rank in a live two-class queue forces heap handoff.
    start(9,65535); start(8,2);
    c.advance(full,small);
    c.advance(full,small);
    CHECK(small.find(5)->entered==6);
    c.transfer(full,small,false);
    while (small.counts().total()) c.advance(full,small);
    full.change(0,{1,1,1}); small.change(0,{1,1,1});
    const auto t=small.now();
    CHECK(full.skip_to(t+70) && small.skip_to(t+70));
    for (U32 i=0;i<20;++i) start(19-i,i%2);
    c.advance(full,small);
    small.prefer_two_queues(false);
    c.advance(full,small);
    small.prefer_two_queues(true);
    c.transfer(full,small,true);
    for (U32 i=20;i<64;++i) start(i,i%2);
    c.advance(full,small);
    while (small.counts().total()) c.advance(full,small);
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
        small.prefer_two_queues(trial%3!=0);
        CHECK(small.prefer_active_mask(true)==(m<=64));
        CHECK(small.prefer_arrival_mask(true));
        const auto initial=(U64{1}<<38)+draw(1000);
        CHECK(full.skip_to(initial) && small.skip_to(initial));
        for (U32 t=0;t<240;++t) {
            if (t%11==5) CHECK(small.prefer_active_mask(t%2==0)==(m<=64 && t%2==0));
            if (t%3==0) {
                const auto id=draw(m);
                auto p=passage();
                full.change(id,p);small.change(id,p);
            }
            std::vector<Request> fresh;
            for (U32 k=0;k<6;++k) {
                auto id=draw(160);
                if (full.find(id)) continue;
                Request r{id,draw(n),draw(n),mask,trial%3==1?draw(2):(draw(6)?draw(3):65535u)};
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

void restart(Compare& c) {
    const Timetable ferry{{{0,11,{1,6}}}};
    std::vector<Link> links{{0,1,{1,2,1}},{0,2,{2,1,2}},{2,1,{1,2,2}}};
    LocalTransit small(3,links,8,ferry,1);
    Transit full(3,links);
    full.set_timetable(ferry);
    std::array<Passage,3> roads{links[0].passage,links[1].passage,links[2].passage};
    CHECK(full.skip_to(88) && small.skip_to(88));
    for (U32 id=8;id--;) {
        const Request r{id,0,1,1};
        CHECK(small.submit(r) && full.submit(r));
    }
    c.advance(full,small);
    CHECK(small.queue_size(0)==8 && small.next_action()==89);
    CHECK(!small.restart_empty(0,roads,1));
    c.equal(full,small);
    while (small.counts().total()) c.advance(full,small);
    const auto end=small.snapshot();
    auto invalid=roads;
    invalid[2].ticks=0;
    CHECK(!small.restart_empty(9,invalid,64) && !small.restart_empty(9,{},64));
    CHECK(!small.restart_empty(UINT64_MAX,roads,64) && !small.restart_empty(0,roads,0));
    CHECK(!small.restart_empty(0,roads,65536) && !small.restart_empty(0,roads,1,0));
    CHECK(end==small.snapshot());
    // Change masks, close the old direct path and use a larger local id.
    // Reopening later must respect the absolute phase of the same ferry.
    roads[0]={1,0,2};
    CHECK(small.restart_empty(0,roads,129,2));
    links[0].passage=roads[0];
    full=Transit(3,links);
    full.set_timetable(ferry);
    c.equal(full,small);
    CHECK(!small.submit({1,0,1,1}));
    CHECK(small.submit({128,0,1,2}) && full.submit({128,0,1,2}));
    c.advance(full,small);
    CHECK(small.find(128)->link==1 && small.find(128)->due==2);
    while (small.counts().total()) c.advance(full,small);
    const auto retained=small.payload_bytes();
    roads[0]={4,1,2};
    roads[1].capacity=0;
    CHECK(small.restart_empty(12,roads,1,2) && small.payload_bytes()==retained);
    links[0].passage=roads[0];
    links[1].passage=roads[1];
    full=Transit(3,links);
    full.set_timetable(ferry);
    CHECK(full.skip_to(12) && !small.submit({1,0,1,2}));
    CHECK(small.submit({0,0,1,2}) && full.submit({0,0,1,2}));
    c.advance(full,small);
    CHECK(small.find(0)->link==0 && small.find(0)->entered==12);
    while (small.counts().total()) c.advance(full,small);
}

void active_mask(Compare& c) {
    std::vector<Link> roads(64,{0,1,{1,0}});
    roads.back().passage.capacity=1;
    LocalTransit small(2,roads,100);
    Transit full(2,roads);
    for (U32 i=0;i<10;++i) {
        CHECK(full.submit({i,0,1}) && small.submit({i,0,1}));
    }
    c.advance(full,small);
    CHECK(small.prefer_active_mask(true));
    CHECK(small.queue_size(63)==9);
    CHECK(small.prefer_arrival_mask(true));
    c.transfer(full,small,true);
    c.advance(full,small);
    full.change(63,{1,0});
    small.change(63,{1,0});
    CHECK(!small.prefer_active_mask(false));
    c.equal(full,small);
    CHECK(small.prefer_active_mask(true));
    c.advance(full,small);
    auto state=full.snapshot();
    state.links.emplace_back(Link{0,1,{1,2}});
    // A blocked trip is no longer valid if the new road is available.
    CHECK(!small.restore(state));
    c.equal(full,small);
    state.links.back().passage.capacity=0;
    CHECK(full.restore(state) && small.restore(state) && !small.prefer_active_mask(true));
    full.change(64,{1,2});
    small.change(64,{1,2});
    while (small.counts().total()) c.advance(full,small);
}

void arrivals(Compare& c) {
    for (auto count:{1u,64u,1024u,4096u,4097u,65535u}) {
        LocalTransit small(1,{},count);
        Transit full(1,{});
        CHECK(small.prefer_arrival_mask(true)==(count<=4096));
        for (U32 i=count;i>0;) {
            const Request req{--i,0,0};
            CHECK(full.submit(req) && small.submit(req));
            i=i<63?0:i-62;
        }
        c.advance(full,small);
        CHECK(!small.counts().total());
        CHECK(small.restart_empty(0,{},4097));
        CHECK(!small.prefer_arrival_mask(true));
    }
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
    pair_queues(counts);
    random_inputs(counts);
    bounds(counts);
    restart(counts);
    active_mask(counts);
    arrivals(counts);
    invalid();
    std::cout<<"steps="<<counts.steps<<" compared="<<counts.records
             <<" admissions="<<counts.admissions<<" arrivals="<<counts.arrivals
             <<" transfers="<<counts.transfers<<" result=PASS\n";
}
