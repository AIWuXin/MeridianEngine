#include "check.hpp"
#include <meridian/directions.hpp>
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <iostream>
#include <numeric>
#include <random>

using namespace meridian;
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
U64 lookups=0,ticks=0;

void dense(Executor& one,Executor& many) {
    std::mt19937 random(72391);
    auto draw=[&](U32 n){return static_cast<U32>(random()%n);};
    for (U32 repeat=0;repeat<36;++repeat) {
        const U32 n=repeat==0?1:20+draw(145);
        std::vector<Link> edges;
        const auto profile=RouteProfile{1+draw(7),1+draw(3)};
        const auto count=repeat==0?0:n*(1+draw(12));
        for (U32 j=0;j<count;++j) {
            Passage p{1+draw(10),draw(5),draw(8),draw(4)};
            if (repeat%3==1 && !(j%4)) p.penalty=UINT32_MAX-p.ticks;
            edges.push_back({draw(n),draw(n),p});
            if (j%7==0) edges.push_back(edges.back());
        }
        Routes network(n,edges,n+1);
        std::vector<NodeId> targets(n);
        std::iota(targets.begin(),targets.end(),0u);
        auto a=DirectionTable::build(network,targets,many,profile);
        CHECK(a && a->nodes()==n && a->destinations()==n && a->profile()==profile);
        const auto bytes=a->payload_bytes();
        std::reverse(targets.begin(),targets.end());
        targets.push_back(0);
        CHECK(!DirectionTable::build(network,targets,many,profile,bytes-1));
        auto b=DirectionTable::build(network,targets,one,profile,bytes);
        CHECK(b && b->payload_bytes()==bytes && b->destinations()==n);
        CHECK(!b->lookup(n,0) && !b->lookup(0,n));
        CHECK(network.set_directions({&*a,1}));
        CHECK(network.stats().direction_bytes==bytes && network.stats().active_tables==1);
        for (U32 to=0;to<n;++to) for (U32 from=0;from<n;++from) {
            // next() is the full cost oracle, never a compressed lookup.
            const auto expected=network.next(from,to,profile.access,profile.units);
            CHECK(a->lookup(from,to)==expected.via && b->lookup(from,to)==expected.via);
            CHECK(network.first_link(from,to,profile.access,profile.units)==expected.via);
            ++lookups;
        }
        CHECK(network.stats().direction_queries==U64{n}*n);
        CHECK(network.set_directions({}) && !network.stats().direction_tables);
    }
}

void traffic(Executor& pool,bool batches) {
    const std::vector<Link> links{
        {0,1,{2,2,3}},{1,3,{3,1,3}},{0,2,{1,4,3}},{2,3,{4,1,1}},
        {2,3,{4,3,3}},{3,0,{1,3,3}},{0,1,{2,2,3}},{1,3,{6,2,3}}};
    const std::array<NodeId,2> targets{3,0};
    Routes map(4,links);
    auto build=[&](RouteProfile p){ return DirectionTable::build(map,targets,pool,p).value(); };
    auto open=build({1,1}),wide=build({2,2});
    map.change(1,{3,0,3});
    auto shut=build({1,1});
    CHECK(open.lookup(0,3)==0u && !open.lookup(0,2) && open.lookup(2,3)==3u);
    CHECK(shut.lookup(0,3)==2u && wide.lookup(2,3)==4u);
    const std::array tables{open,wide,shut};
    // Closing a one-seat edge cannot affect two-seat requests.
    CHECK(map.set_directions(tables) && map.stats().active_tables==2);
    map.change(1,{1,1,3,2}); // Same profile cost, different actual duration.
    CHECK(map.stats().active_tables==2 && map.first_link(0,3,1)==0);
    map.change(3,{4,1,2});
    CHECK(map.stats().active_tables==1 && map.first_link(2,3,1)==4);
    map.change(4,{4,1,3});
    CHECK(!map.stats().active_tables && map.first_link(2,3,2,2)==no_link);
    map.change(3,links[3].passage);
    map.change(4,links[4].passage);
    CHECK(map.stats().active_tables==2);

    Transit reference(4,links),fast(4,links);
    CHECK(fast.set_directions(tables));
    if (batches) {
        fast.prefer_batched_directions(true);
        fast.prefer_packed_moves(Transit::MovePacking::combine);
    }
    Transit other(4,{{0,1,{2,2,3}}});
    CHECK(!other.set_directions(tables));
    auto bad=links;
    bad[0].to=3;
    auto alien=DirectionTable::build(Routes(4,bad),targets,pool).value();
    CHECK(!fast.set_directions(std::array{open,alien}) && fast.network().stats().direction_tables==3);
    std::vector<Admission> a,b;
    U64 hits=0,direct=0;
    for (U32 at=0;at<700;++at) {
        auto update=[&](LinkId id,Passage p){reference.change(id,p);fast.change(id,p);};
        if (at%40==3) update(1,{3,0,3});
        if (at%40==25) update(1,links[1].passage);
        if (at%40==10) update(2,{3,2,3,1});
        if (at%40==13) update(2,links[2].passage);
        if (at%40==6) update(1,{9,0,3,2});
        if (at==400 || at==500) {
            Timetable table{{{1,5,{0,3}}},at==400?ServiceRouting::earliest:ServiceRouting::fixed_cost};
            fast.set_timetable(table);
            reference.set_timetable(table);
        }
        for (U32 j=0;j<4;++j) {
            Request r{U64{at}*4+j,0,j==3?2u:3u,j==1?2u:1u,j%2,j==1?2u:1u};
            CHECK(reference.submit(r) && fast.submit(r));
        }
        auto x=reference.step(at%7==1?2u:UINT32_MAX,&a);
        auto y=fast.step(at%7==1?2u:UINT32_MAX,&b);
        CHECK(a==b && std::ranges::equal(x,y) && reference.snapshot()==fast.snapshot());
        if (at%63==5) {
            hits+=fast.network().stats().direction_queries;
            direct+=fast.batched_directions();
            CHECK(fast.restore(reference.snapshot()) && fast.network().stats().direction_tables==3);
        }
        ++ticks;
    }
    CHECK(hits>500 && (direct>0)==batches);
    CHECK(fast.restore(Transit(4,bad).snapshot()) && !fast.network().stats().direction_tables);
    THROWS_AS(std::invalid_argument,DirectionTable::build(map,{},pool));
    THROWS_AS(std::invalid_argument,DirectionTable::build(map,targets,pool,{0,1}));
    THROWS_AS(std::invalid_argument,DirectionTable::build(map,targets,pool,{1,0}));
    THROWS_AS(std::out_of_range,DirectionTable::build(map,std::array{4u},pool));
}
}
int main() {
    Executor one(1),many(4);
    dense(one,many);
    traffic(many,false);
    traffic(many,true);
    std::cout<<"directions="<<lookups<<" replay="<<ticks<<" result=PASS\n";
}
