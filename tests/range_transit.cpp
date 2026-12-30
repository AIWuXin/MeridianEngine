#include "check.hpp"
#include <meridian/codec.hpp>
#include <meridian/directions.hpp>
#include <algorithm>
#include <array>
#include <iostream>
#include <random>
#include <sstream>
#include <vector>

namespace {
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;

std::string bytes(const TransitRuns& state,bool unchecked=false) {
    std::ostringstream os(std::ios::binary);
    ArchiveWriter out(os,{2,37,state.heads.now});
    if (unchecked) {
        write_transit(out,5,state.heads);
        out.begin({6,1,4ULL*state.lengths.size()});
        out.array<U32>(state.lengths);
        out.end();
    } else write_transit_runs(out,5,state);
    out.finish();
    return os.str();
}
TransitRuns read(const std::string& image,U32 trips=UINT32_MAX,U32 runs=UINT32_MAX) {
    std::istringstream stream(image,std::ios::binary);
    ArchiveReader in(stream);
    auto data=read_transit_runs(in,5,trips,{100,100,runs});
    in.finish();
    return data;
}

void boundaries() {
    const U64 id=UINT64_MAX-U64{UINT32_MAX}+1;
    RangeTransit flow(2,{{0,1,{7,UINT32_MAX}}});
    CHECK(read(bytes(flow.snapshot()),0,0)==flow.snapshot());
    flow.set_timetable({{{0,29,{0}}}});
    CHECK(!flow.submit({UINT64_MAX,0,1},2) && !flow.submit({0,1,0},0));
    CHECK(!flow.submit({17,0,2}) && !flow.submit({17,0,1,0}));
    CHECK(!flow.submit({17,0,1,1,1,0}));
    CHECK(flow.submit({id,0,1,1,0,UINT32_MAX},UINT32_MAX));
    CHECK(flow.find(id) && flow.find(UINT64_MAX) && !flow.find(id-1));
    CHECK(!flow.submit({0,0,1}) && !flow.skip_to(1));
    CHECK(flow.stats().runs==1 && flow.counts().pending==UINT32_MAX);
    std::vector<AdmissionRun> moves;
    CHECK(flow.step(UINT32_MAX,&moves).empty());
    CHECK(moves.size()==1 && moves.front()==AdmissionRun{{id,0,UINT32_MAX,0,7},1});
    CHECK(flow.stats().runs==2 && flow.stats().splits==1);
    CHECK(flow.queue_size(0)==UINT32_MAX-1 && flow.queue_load(0)==U64{UINT32_MAX}*(UINT32_MAX-1));
    const auto last=flow.queue_position(UINT64_MAX);
    CHECK(last && last->ahead==UINT32_MAX-2 && last->next==29 && last->entry==29ULL*(UINT32_MAX-1));
    const auto snapshot=flow.snapshot();
    CHECK(snapshot.valid() && !snapshot.valid(UINT32_MAX-1));
    const auto data=bytes(snapshot);
    CHECK(data.size()<1024 && read(data,UINT32_MAX,2)==snapshot);
    THROWS_AS(std::length_error,snapshot.expand(30'000'000));
    THROWS_AS(ArchiveError,read(data,UINT32_MAX-1));
    THROWS_AS(ArchiveError,read(data,UINT32_MAX,1));
    CHECK(flow.restore(snapshot));
    CHECK(flow.next_action()==7 && !flow.skip_to(8) && flow.skip_to(7));
    auto arrivals=flow.step();
    CHECK(arrivals.size()==1 && arrivals[0]==ArrivalRun{{id,0,7,0,1},1});
    CHECK(!flow.find(id) && flow.next_action()==29 && !flow.skip_to(30));
    CHECK(!flow.submit({id,0,1},2)); // overlap its neighbor by one
    CHECK(flow.submit({id,1,1}) && !flow.submit({id,1,1}));
    CHECK(flow.step().front().first.id==id);
    CHECK(flow.skip_to(29));
    CHECK(flow.step(UINT32_MAX,&moves).empty() && moves.size()==1 && moves[0].first.id==id+1);
    flow.change(0,{1,0});
    CHECK(flow.counts().pending==UINT32_MAX-2);
    CHECK(flow.step().empty() && flow.counts().blocked==UINT32_MAX-2);
    CHECK(flow.skip_to(36) && flow.step().size()==1 && flow.next_action()==UINT64_MAX);
    CHECK(flow.restore(read(bytes(flow.snapshot()))));
    flow.change(0,{2,UINT32_MAX});
    CHECK(flow.next_action()==37);
    CHECK(flow.step(123).empty() && flow.counts().queued==123);
    CHECK(flow.stats().splits==1);
    RangeTransit end(2,{{0,1,{UINT32_MAX,5}}});
    CHECK(end.skip_to(UINT64_MAX-UINT32_MAX));
    CHECK(end.submit({18,0,1},3));
    CHECK(end.step().empty() && end.find(20)->due==UINT64_MAX);
    CHECK(end.restore(end.snapshot()) && !end.skip_to(UINT64_MAX));
    THROWS_AS(std::overflow_error,end.step());
}

void malformed() {
    RangeTransit flow(2,{{0,1,{3,5}}});
    CHECK(flow.submit({25,0,1},4));
    CHECK(flow.submit({10,0,1},4));
    CHECK(flow.submit({14,0,1},2));
    CHECK(!flow.submit({8,1,0},3) && !flow.submit({15,1,0},3));
    CHECK(!flow.submit({16,0,1},10));
    CHECK(flow.stats().runs==2 && flow.counts().pending==10);
    const auto good=flow.snapshot();
    CHECK(good.lengths==std::vector<U32>{6,4});
    auto reject=[&](TransitRuns broken) {
        CHECK(!broken.valid() && !flow.restore(broken) && flow.snapshot()==good);
        THROWS_AS(std::invalid_argument,broken.expand(1000));
        THROWS_AS(ArchiveError,bytes(broken));
        THROWS_AS(ArchiveError,read(bytes(broken,true)));
    };
    auto bad=good;
    bad.lengths.pop_back(); reject(bad);
    bad=good; bad.lengths[1]=0; reject(bad);
    bad=good; bad.lengths[0]=16; reject(bad);
    bad=good; bad.lengths[0]=15; reject(bad); // non-maximal
    bad=good; bad.heads.journeys[1].request.id=UINT64_MAX-1; reject(bad);
    bad=good; bad.heads.journeys[1].request.id=3; reject(bad);
    bad=good; bad.heads.journeys[1].request.origin=2;
    CHECK(bad.valid() && !flow.restore(bad) && flow.snapshot()==good);
    auto ordinary=good.expand(10);
    std::reverse(ordinary.journeys.begin(),ordinary.journeys.end());
    CHECK(TransitRuns::compress(ordinary)==good);
    ordinary.journeys[0].request.id=ordinary.journeys[1].request.id;
    THROWS_AS(std::invalid_argument,TransitRuns::compress(ordinary));
    THROWS_AS(std::invalid_argument,flow.step(9,nullptr,std::array<std::uint8_t,1>{1}));
    std::vector<AdmissionRun> trace;
    THROWS_AS(std::invalid_argument,flow.step(9,&trace,std::array<std::uint8_t,2>{0,1}));
    THROWS_AS(std::invalid_argument,flow.change(0,{0,1}));
    THROWS_AS(std::out_of_range,flow.change(7,{1,1}));
    THROWS_AS(std::invalid_argument,flow.set_timetable({{{1,10,{1,8}}}}));
    CHECK(flow.snapshot()==good);
}

template<class Values,class Runs>
void check_trace(const Values& values,const Runs& runs) {
    std::size_t i=0;
    for (std::size_t r=0;r<runs.size();++r) {
        const auto& row=runs[r];
        CHECK(row.count);
        if (r) {
            const auto& prev=runs[r-1];
            auto earlier=prev.first;
            earlier.id+=prev.count;
            CHECK(earlier.id<=row.first.id && earlier!=row.first);
        }
        for (U32 k=0;k<row.count;++k) {
            auto v=row.first; v.id+=k;
            CHECK(i<values.size() && values[i]==v);
            ++i;
        }
    }
    CHECK(i==values.size());
}

void differential() {
    constexpr U32 nodes=8;
    std::vector<Link> streets;
    for (U32 i=0;i<nodes;++i) {
        streets.push_back({i,(i+1)%nodes,{1+i%4,9+i}});
        streets.push_back({i,(i+3)%nodes,{1+i%3,11+i}});
        streets.push_back({i,(i+5)%nodes,{2,12}});
    }
    RangeTransit packed(nodes,streets);
    Transit plain(nodes,streets);
    const Tick start=4'294'967'100ULL;
    CHECK(packed.skip_to(start) && plain.skip_to(start));
    Executor pool(3);
    const auto table=DirectionTable::build(plain.network(),std::array{1u,2u,3u},pool);
    CHECK(table && packed.set_directions({&*table,1}));
    std::mt19937 rng(3159265);
    const auto pick=[&](U32 n){return static_cast<U32>(rng()%n);};
    std::vector<Admission> entries;
    std::vector<AdmissionRun> admission;
    std::vector<std::uint8_t> mask(streets.size());
    U64 issued=0,delivered=0,decisions=0,positions=0,checks=0,splits=0,reloads=0;
    const auto rollout=[&](U32 step) {
        if (step==1200 || step%111==0) {
            for (U32 i=0;i<streets.size();++i) {
                auto p=streets[i].passage;
                if (step>=1200) p.capacity=4000;
                packed.change(i,p);
                plain.change(i,p);
            }
            plain.set_timetable({}); packed.set_timetable({});
        } else if (step<1200 && step%7==1) {
            const U32 edge=pick(static_cast<U32>(streets.size()));
            Passage p{1+pick(6),pick(17),pick(8),pick(5)};
            packed.change(edge,p); plain.change(edge,p);
        }
        if (step<1200 && step%29==6) {
            Timetable t{{{0,7,{0,5}},{3,3,{2}},{9,6,{2,3,4}},{12,5,{1,2}}},
                pick(2)?ServiceRouting::earliest:ServiceRouting::fixed_cost};
            plain.set_timetable(t); packed.set_timetable(t);
        }
        if (step<1200 && packed.counts().total()<1900) {
            const U32 groups=pick(7);
            for (U32 i=0;i<groups;++i) {
                const U32 n=1+pick(18);
                const U64 id=U64{1500-step}*500+U64{i}*30;
                Request r{id,pick(nodes),pick(nodes),1+pick(7),pick(3),1+pick(6)};
                if (i==0) {r.access=UINT32_MAX; r.units=1;}
                CHECK(packed.submit(r,n));
                CHECK(!packed.submit(r,n+1));
                for (U32 k=n;k;--k) {
                    r.id=id+k-1;
                    CHECK(plain.submit(r));
                }
                issued+=n;
            }
        }
        auto budget=step%3==0 || step>=1200?UINT32_MAX:pick(96);
        for (auto& flag:mask) flag=static_cast<std::uint8_t>(pick(2));
        const auto filter=step%2?std::span<const std::uint8_t>(mask):std::span<const std::uint8_t>{};
        auto arrive=plain.step(budget,&entries,filter);
        auto runs=packed.step(budget,&admission,filter);
        check_trace(arrive,runs); check_trace(entries,admission);
        delivered+=arrive.size();
        decisions+=entries.size();
        auto a=plain.counts(),b=packed.counts();
        CHECK(a.pending==b.pending && a.queued==b.queued && a.moving==b.moving && a.blocked==b.blocked);
        CHECK(b.total()+delivered==issued && plain.now()==packed.now());
        CHECK(plain.next_action()==packed.next_action());
        for (U32 i=0;i<streets.size();++i) {
            CHECK(plain.queue_size(i)==packed.queue_size(i));
            CHECK(plain.queue_load(i)==packed.queue_load(i));
        }
        auto source=plain.snapshot();
        auto compact=packed.snapshot();
        CHECK(compact.valid() && compact.expand(4000)==source);
        CHECK(compact==TransitRuns::compress(source));
        for (auto& j:source.journeys) {
            const auto id=j.request.id;
            CHECK(packed.find(id)==j);
            ++checks;
            if (j.stage==Stage::queued && (id+step)%23==0) {
                CHECK(packed.queue_position(id)==plain.queue_position(id));
                ++positions;
            }
        }
        if (step%23==1) {
            splits+=packed.stats().splits;
            auto saved=read(bytes(compact),4000);
            CHECK(plain.restore(saved.expand(4000)));
            CHECK(packed.restore(TransitRuns::compress(source)));
            CHECK(saved==packed.snapshot());
            ++reloads;
        }
    };
    for (U32 i=0;i<1260;++i) rollout(i);
    CHECK(!packed.counts().total() && plain.next_action()==UINT64_MAX);
    CHECK(issued>10000 && issued==delivered && splits>500 && positions>500 && decisions>issued);
    std::cout<<"steps=1260 issued="<<issued<<" inspected="<<checks<<" positions="<<positions
             <<" splits="<<splits<<" admissions="<<decisions<<" reloads="<<reloads<<'\n';
}
}
int main() {
    boundaries();
    malformed();
    differential();
}
