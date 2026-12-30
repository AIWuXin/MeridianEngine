#include "route_oracle.hpp"
#include <meridian/executor.hpp>
#include <meridian/range_transit.hpp>
#include <algorithm>
#include <array>
#include <iostream>
#include <random>
#include <vector>

namespace {
void detour() {
    // Leave A, cross B and return to A. Direct and detour can also
    // tie, with the lowest edge id on the indirect route.
    std::vector<Link> edges{{0,1,{1,3}},{1,4,{1,3}},{4,5,{1,3}},
        {5,2,{1,3}},{2,3,{1,3}},{0,3,{6,3}},{0,1,{1,3}},{6,7,{4,3}}};
    constexpr std::array sizes{4u,2u,2u};
    constexpr std::array profiles{RouteProfile{1,1},RouteProfile{1,3}};
    Routes graph(8,edges);
    CHECK(graph.next(0,3,1)==Hop{0,5}); // preexisting full tree
    CHECK(graph.prepare_regions(sizes,profiles,{2}));
    auto stats=graph.region_stats();
    CHECK(stats.gates==4 && stats.crossings==2 && stats.regions==3);
    CHECK(stats.destinations==2 && stats.profiles==2 && stats.payload_bytes>0);
    CHECK(graph.next(0,3,1)==Hop{0,5});
    CHECK(graph.first_link(0,3,1)==0);
    CHECK(graph.region_stats().queries==2 && graph.region_stats().hits==1);
    graph.change(1,{2,3});
    CHECK(graph.next(0,3,1)==Hop{0,6});
    CHECK(graph.region_stats().gate_searches==2);
    CHECK(!graph.region_stats().region_rebuilds && graph.region_stats().target_rebuilds==1);
    graph.change(1,{2,2});
    CHECK(graph.next(0,3,1)==Hop{0,6});
    CHECK(graph.region_stats().gate_searches==2); // capacity remains enough
    CHECK(graph.next(0,3,1,3)==Hop{5,6});
    graph.change(2,{2,3});
    graph.change(2,{3,3});
    CHECK(graph.next(0,3,1)==Hop{5,6});
    CHECK(graph.region_stats().region_rebuilds==1 && graph.region_stats().target_rebuilds==2);
    graph.change(5,{6,0});
    CHECK(graph.next(0,3,1)==Hop{0,8});
    CHECK(graph.region_stats().region_rebuilds==2 && graph.region_stats().target_rebuilds==3);
    CHECK(!graph.next(0,3,1,3).reachable());
    CHECK(graph.next(0,3,2,1)==Hop{0,8}); // unprepared profile
    CHECK(graph.next(6,7,1,3)==Hop{7,4});
    CHECK(!graph.next(3,6,1).reachable());
    CHECK(graph.next(2,2,0)==Hop{no_link,0});
    CHECK(!graph.next(0,1,0).reachable());
    THROWS_AS(std::invalid_argument,graph.next(0,1,1,0));
    THROWS_AS(std::out_of_range,graph.first_link(8,1,1));
    // A failed replacement cannot evict a prepared index or damage it.
    const auto prior=graph.region_stats();
    CHECK(!graph.prepare_regions(sizes,profiles,{2,stats.payload_bytes-1}));
    CHECK(!graph.prepare_regions(sizes,profiles,{1,1}));
    THROWS_AS(std::invalid_argument,graph.prepare_regions(std::array{2u,0u,6u},profiles));
    THROWS_AS(std::invalid_argument,graph.prepare_regions(std::array{UINT32_MAX,9u},profiles));
    THROWS_AS(std::invalid_argument,graph.prepare_regions(std::array{1u},profiles));
    THROWS_AS(std::invalid_argument,graph.prepare_regions({},profiles));
    THROWS_AS(std::invalid_argument,graph.prepare_regions(sizes,{}));
    THROWS_AS(std::invalid_argument,graph.prepare_regions(sizes,profiles,{0}));
    THROWS_AS(std::invalid_argument,graph.prepare_regions(sizes,std::array{RouteProfile{0,1}}));
    THROWS_AS(std::invalid_argument,graph.prepare_regions(sizes,std::array{RouteProfile{1,0}}));
    THROWS_AS(std::invalid_argument,graph.prepare_regions(sizes,std::array<RouteProfile,5>{}));
    THROWS_AS(std::invalid_argument,graph.prepare_regions(sizes,std::array{profiles[0],profiles[0]}));
    CHECK(graph.region_stats().queries==prior.queries);
    CHECK(graph.prepare_regions(sizes,profiles,{2,stats.payload_bytes}));
    auto moved=std::move(graph);
    compare(moved,1,8);
    CHECK(moved.region_stats().evictions==6);
    CHECK(moved.prepare_regions({},{}));
    CHECK(moved.region_stats().profiles==0);
    compare(moved,1,8);
}

void limits() {
    const std::array profiles{RouteProfile{1,UINT32_MAX}};
    Routes empty(7,{});
    CHECK(empty.prepare_regions(std::array{1u,5u,1u},profiles));
    compare(empty,1,7,UINT32_MAX);
    CHECK(!empty.region_stats().gate_searches);
    std::vector<Link> chain;
    for (U32 i=0;i<6;++i) chain.push_back({i,i+1,{UINT32_MAX,UINT32_MAX}});
    Routes graph(7,chain);
    CHECK(graph.prepare_regions(std::array{2u,3u,2u},profiles));
    CHECK(graph.next(0,6,1,UINT32_MAX)==Hop{0,6ull*UINT32_MAX});
    compare(graph,1,7,UINT32_MAX);
    CHECK(graph.prepare_regions(std::array{7u},profiles,{UINT32_MAX}));
    compare(graph,1,7,UINT32_MAX);
    CHECK(graph.region_stats().destinations==7 && !graph.region_stats().gates);

    // Swapping a prepared replacement must take the index with it.
    Transit a(7,chain),b(7,chain);
    CHECK(b.prepare_regions(std::array{2u,3u,2u},profiles));
    b.change(2,{1,0});
    CHECK(a.exchange_passages(b));
    CHECK(!a.route(0,6,profiles[0]).reachable() && a.network().region_stats().queries==1);
    CHECK(b.route(0,6,profiles[0]).reachable() && !b.network().region_stats().queries);
    auto backup=a.freeze();
    a.change(2,chain[2].passage);
    CHECK(a.route(0,6,profiles[0]).reachable());
    CHECK(a.restore(backup.snapshot()) && !a.network().region_stats().profiles);
    CHECK(!a.route(0,6,profiles[0]).reachable());
}

void differential() {
    Executor parallel(4);
    std::mt19937 rng(78);
    auto random=[&](U32 limit){return static_cast<U32>(rng()%limit);};
    constexpr std::array profiles{RouteProfile{1,1},RouteProfile{2,3},
                                  RouteProfile{3,1},RouteProfile{1,4}};
    Cost pairs=0,evictions=0,repairs=0;
    for (U32 trial=0;trial<24;++trial) {
        const U32 n=6+random(11);
        std::vector<U32> parts;
        for (auto rest=n;rest;) {
            parts.push_back(1+random(std::min(7u,rest)));
            rest-=parts.back();
        }
        auto passage=[&]() -> Passage {
            if (!random(10)) return {UINT32_MAX,random(6),random(4)};
            return {random(4)+1,random(6),random(4),random(3)};
        };
        std::vector<Link> edges;
        for (U32 e=0;e<4*n;++e) edges.push_back({random(n),random(n),passage()});
        Routes g(n,edges);
        CHECK(g.prepare_regions(parts,profiles,{1+random(n+4)},trial%2?&parallel:nullptr));
        for (U32 k=0;k<38;++k) {
            for (U32 e=0;e<=k%3;++e) g.change(random(4*n),passage());
            for (auto p:profiles) {
                compare(g,p.access,n,p.units);
                pairs+=n*n;
            }
        }
        const auto s=g.region_stats();
        CHECK(!g.stats().builds && s.queries==2ull*38*profiles.size()*n*(n-1));
        evictions+=s.evictions;
        repairs+=s.region_rebuilds;
    }
    CHECK(evictions && repairs);
    std::cout<<"pairs="<<pairs<<" evictions="<<evictions<<" rebuilds="<<repairs<<'\n';
}
}
int main() {
    detour();
    limits();
    differential();
}
