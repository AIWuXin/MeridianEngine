#include "check.hpp"
#include <meridian/range_transit.hpp>
#include <meridian/executor.hpp>
#include <algorithm>
#include <array>
#include <iostream>
#include <numeric>
#include <random>
#include <vector>

namespace {
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;

void parallel() {
    constexpr U32 regions=9;
    std::vector<Link> links;
    Timetable t;
    t.routing=ServiceRouting::earliest;
    std::array<NetworkExtent,regions> plan{};
    for (U32 d=0;d<regions;++d) {
        const auto a=d*4;
        links.insert(links.end(),{{a,a+1,{1,9}},{a+1,a+2,{5,7}},{a+2,a+3,{1,8}},
                                  {a+1,a+3,{13,6}},{a+3,a,{4,10}}});
        t.lines.push_back({d*5+1,8,{0,2,5}});
        plan[d]={4,5};
    }
    RangeTransit world(4*regions,links);
    world.set_timetable(t);
    std::vector<RangeTransit> group;
    for (auto& part:partition_transit(world.snapshot(),plan))
        CHECK(group.emplace_back(1,std::vector<Link>{}).restore(std::move(part)));

    Executor workers(4);
    std::array<TransitRuns,regions> states;
    std::array<std::vector<ArrivalRun>,regions> land;
    std::vector<ArrivalRun> merged;
    U64 arrived=0,sent=0,checks=0;
    for (U32 step=0;step<580;++step) {
        for (U32 d=0;d<regions;++d) {
            const auto offset=4*d;
            if (step<192 && !(step%6)) {
                const auto id=(static_cast<U64>(step)*regions+(7*d)%regions)*256;
                const auto target=step%4?3u:2u;
                const auto n=11+(step+d)%20;
                CHECK(world.submit({id,offset,offset+target,1,step%3,1+step%2},n));
                CHECK(group[d].submit({id,0,target,1,step%3,1+step%2},n));
                sent+=n;
            }
            if (step==87+d || step==143+d) {
                Passage p{5,step<100?0u:7u};
                world.change(d*5+1,p);
                group[d].change(1,p);
            }
        }
        auto list=world.step();
        workers.run(regions,1,[&](U32,Range slice) {
            for (U32 i=slice.begin;i<slice.end;++i) {
                auto local=group[i].step();
                land[i].assign(local.begin(),local.end());
                states[i]=group[i].snapshot();
            }
        });
        merged.clear();
        for (auto& port:land) merged.insert(merged.end(),port.begin(),port.end());
        std::sort(merged.begin(),merged.end(),[](auto& a,auto& b){return a.first.id<b.first.id;});
        CHECK(std::equal(list.begin(),list.end(),merged.begin(),merged.end()));
        for (auto& a:list) arrived+=a.count;
        auto state=assemble_transit(states);
        CHECK(state==world.snapshot());
        checks+=world.counts().total();
        auto parts=partition_transit(state,plan);
        CHECK(std::equal(parts.begin(),parts.end(),states.begin(),states.end()));
        if (step%37==15) {
            CHECK(world.restore(state));
            for (U32 i=0;i<regions;++i) CHECK(group[i].restore(std::move(parts[i])));
        }
    }
    CHECK(arrived==sent && !world.counts().total() && checks>10000);
    std::cout<<"parallel_steps=580 completed="<<arrived<<" checked_active="<<checks<<'\n';
}

void invalid() {
    RangeTransit graph(4,{{0,1,{2,2}},{2,3,{1,3}}});
    CHECK(graph.submit({12,0,1},4) && graph.submit({16,2,3},7));
    CHECK(graph.step().empty());
    constexpr std::array layout{NetworkExtent{2,1},NetworkExtent{2,1}};
    auto all=graph.snapshot();
    const auto divided=partition_transit(all,layout);
    CHECK(assemble_transit(divided)==all);
    THROWS_AS(std::invalid_argument,assemble_transit({}));
    THROWS_AS(std::invalid_argument,partition_transit(all,{}));
    THROWS_AS(std::invalid_argument,partition_transit(all,std::array{NetworkExtent{0,1},NetworkExtent{4,1}}));
    THROWS_AS(std::invalid_argument,partition_transit(all,std::array{NetworkExtent{4,1}}));
    auto part=divided;
    part[1].heads.now=0;
    THROWS_AS(std::invalid_argument,assemble_transit(part));
    part=divided; part[1].heads.journeys[0].request.id=14;
    THROWS_AS(std::invalid_argument,assemble_transit(part));
    part=divided; part[1].heads.journeys[0].link=1;
    THROWS_AS(std::invalid_argument,assemble_transit(part));
    part=divided; part[1].heads.nodes=UINT32_MAX;
    THROWS_AS(std::invalid_argument,assemble_transit(part));
    part=divided; part[0].heads.timetable={{{0,5,{3}}},ServiceRouting::earliest};
    THROWS_AS(std::invalid_argument,assemble_transit(part));
    auto bad=all;
    bad.heads.links[0].to=2;
    THROWS_AS(std::invalid_argument,partition_transit(bad,layout));
    bad=all; bad.heads.journeys[0].request.destination=3;
    THROWS_AS(std::invalid_argument,partition_transit(bad,layout));
    bad=all; bad.heads.journeys[0].request.origin=UINT32_MAX;
    THROWS_AS(std::invalid_argument,partition_transit(bad,layout));
    bad=all; bad.heads.journeys[0].link=1;
    THROWS_AS(std::invalid_argument,partition_transit(bad,layout));
    bad=all; bad.heads.timetable=part[0].heads.timetable;
    THROWS_AS(std::invalid_argument,partition_transit(bad,layout));
    RangeTransit isolated(2,{});
    CHECK(isolated.submit({1,0,0},42));
    CHECK(assemble_transit(partition_transit(isolated.snapshot(),
        std::array{NetworkExtent{1,0},NetworkExtent{1,0}}))==isolated.snapshot());
}

void fragmentation() {
    // Insert out of order, split and drain in a different order. Widely
    // spaced ids force gaps to span separators after old pages retire.
    RangeTransit ranges(1,{});
    std::mt19937 rng(577);
    std::vector<U32> keys(3072);
    std::iota(keys.begin(),keys.end(),0u);
    for (U32 pass=0;pass<5;++pass) {
        std::shuffle(keys.begin(),keys.end(),rng);
        auto id=[](U32 k){return (U64{k}<<45)+k;};
        for (auto k:keys) {
            CHECK(ranges.submit({id(k),0,0,7,k%13},11));
            CHECK(!ranges.submit({id(k)+9,0,0},9));
            if (k) CHECK(!ranges.submit({id(k)-10,0,0},11));
        }
        auto state=ranges.snapshot();
        CHECK(state.valid() && state.lengths.size()==keys.size());
        U64 count=0;
        while (ranges.counts().total()) {
            for (auto a:ranges.step(257)) {
                CHECK(!ranges.find(a.first.id));
                count+=a.count;
            }
            CHECK(count+ranges.counts().total()==keys.size()*11);
            auto saved=ranges.snapshot();
            CHECK(saved.valid());
            for (std::size_t i=0;i<saved.lengths.size();i+=29) {
                auto& first=saved.heads.journeys[i];
                CHECK(ranges.find(first.request.id)==first);
                CHECK(ranges.find(first.request.id+saved.lengths[i]-1));
                CHECK(!ranges.find(first.request.id+saved.lengths[i]));
            }
        }
        CHECK(count==keys.size()*11 && !ranges.stats().runs);
    }
}
}
int main() {invalid(); parallel(); fragmentation();}
