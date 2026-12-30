#include "check.hpp"
#include <meridian/codec.hpp>
#include <algorithm>
#include <array>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

using namespace meridian;
using U32=std::uint32_t;
constexpr auto earliest=ServiceRouting::earliest;

void boundaries() {
    Transit t(3,{{0,1,{2,2}},{1,2,{1,2}},{0,2,{7,1}}});
    t.set_timetable({{{0,10,{1,6,7}}},earliest});
    const auto initial=t.snapshot();
    auto reject=[&](Timetable table) {
        CHECK(!table.valid(3));
        THROWS_AS(std::invalid_argument,t.set_timetable(table));
        auto bad=initial;
        bad.timetable=std::move(table);
        CHECK(!t.restore(bad) && initial==t.snapshot());
    };
    reject({{},earliest});
    reject({{{0,0,{0}}}});
    reject({{{0,2,{}}}});
    reject({{{0,5,{0,5}}}});
    reject({{{0,5,{4,2}}}});
    reject({{{0,5,{1,1}}}});
    reject({{{0,5,{1}},{0,9,{0}}}});
    reject({{{2,5,{1}},{0,9,{0}}}});
    reject({{{3,5,{0}}}});
    reject({{{1,5,{0}}},static_cast<ServiceRouting>(12)});
    THROWS_AS(std::out_of_range,t.next_departure(3,0));
    THROWS_AS(std::out_of_range,t.plan(4,2,0));
    THROWS_AS(std::invalid_argument,t.plan(0,1,2,{1,0}));
    CHECK(t.next_departure(0,0)==1 && t.next_departure(0,1)==1);
    CHECK(t.next_departure(0,3)==6 && t.next_departure(0,7)==7);
    CHECK(t.next_departure(0,8)==11 && t.next_departure(1,8)==8);
    CHECK(!t.next_departure(0,UINT64_MAX) && t.next_departure(1,UINT64_MAX)==UINT64_MAX);
    CHECK(t.plan(1,1,7)==Hop{no_link,0});
    CHECK(t.plan(0,2,1)==Hop{0,3} && t.plan(0,2,2)==Hop{0,7});
    CHECK(t.plan(0,2,UINT64_MAX)==Hop{0,4});
    CHECK(t.plan(0,2,3,{0,1})==Hop{});
    CHECK(t.service_stats().phases==10 && t.service_stats().hits>0);
    t.change(0,{1,0});
    CHECK(!t.service_stats().label_bytes && !t.next_departure(0,6));
    CHECK(t.plan(0,2,1)==Hop{2,7});
    t.change(0,{1,2,1,100});
    CHECK(t.plan(0,2,1)==Hop{0,2} && t.route(0,2)==Hop{2,7});
    CHECK(t.plan(0,2,1,{2,1})==Hop{2,7} && !t.plan(0,2,1,{2,2}).reachable());
    t.set_timetable({{{0,10,{1,6,7}}}});
    CHECK(t.plan(0,2,1)==t.route(0,2) && !t.service_stats().phases);
    t.set_timetable({});
    CHECK(t.timetable()==Timetable{} && t.next_departure(0,2)==2);
    t.set_timetable({{{0,UINT32_MAX,{UINT32_MAX-1}}},earliest});
    CHECK(!t.service_stats().phases);
    CHECK(t.next_departure(0,0)==UINT32_MAX-1 && !t.next_departure(0,UINT64_MAX));
    CHECK(t.next_departure(0,UINT64_MAX-1)==UINT64_MAX-1);
    CHECK(t.plan(0,1,UINT64_MAX)==Hop{0,UINT32_MAX});
    CHECK(t.plan(0,1,UINT64_MAX-1)==Hop{0,1});
    CHECK(t.service_stats().searches==2);
}

void ties() {
    // Both first links catch the same service. With equal arrival,
    // use the shorter ordinary approach even when the slower id is lower.
    for (U32 period:{9u,1009u}) {
        Transit t(3,{{0,1,{4,2}},{0,1,{1,2}},{1,2,{2,1}}});
        t.set_timetable({{{2,period,{5}}},earliest});
        CHECK(t.plan(0,2,0)==Hop{1,7});
        CHECK(t.plan(0,2,1)==Hop{1,6});
        CHECK(t.plan(0,2,2)==Hop{1,5});
        CHECK(t.plan(0,2,5)==Hop{1,period+2});
        CHECK(t.plan(0,2,5,{1,2})==Hop{});
        CHECK(t.submit({4,0,2}));
        CHECK(t.step().empty() && t.find(4)->link==1);
        for (unsigned step=1;step<=5;++step) CHECK(t.step().empty());
        CHECK(t.find(4)->link==2 && t.find(4)->due==7);
        CHECK(t.step().empty());
        auto arrived=t.step();
        CHECK(arrived.size()==1 && arrived.front()==Arrival{4,0,7,4,2});
    }
}

std::string encode(const TransitState& state) {
    std::ostringstream stream(std::ios::binary);
    ArchiveWriter w(stream,{17,1234,state.now});
    write_transit(w,1,state);
    w.finish();
    return stream.str();
}
TransitState decode(const std::string& bytes,U32 limit=1000) {
    std::istringstream stream(bytes,std::ios::binary);
    ArchiveReader r(stream);
    auto state=read_transit(r,1,{100,100,10000,limit});
    r.finish();
    return state;
}

void boarding() {
    Transit a(2,{{0,1,{4,5}}});
    a.set_timetable({{{0,8,{1,3,7}}},earliest});
    CHECK(a.submit({3,0,1,1,1,2}) && a.submit({2,0,1,1,1,3}));
    CHECK(a.submit({4,0,1,1,1,1}) && a.submit({1,0,1,1,1,3}));
    CHECK(a.step().empty() && a.counts().queued==4 && a.queue_load(0)==9);
    CHECK(!a.queue_position(42));
    CHECK(a.queue_position(1)==QueuePosition{0,0,0,1,1});
    CHECK(a.queue_position(2)==QueuePosition{0,1,3,1,3});
    CHECK(a.queue_position(3)==QueuePosition{0,2,6,1,3});
    CHECK(a.queue_position(4)==QueuePosition{0,3,8,1,7});
    auto bytes=encode(a.snapshot());
    THROWS_AS(ArchiveError,decode(bytes,2));
    auto bad=a.snapshot();
    bad.timetable.lines[0].period=1;
    THROWS_AS(ArchiveError,encode(bad));
    Transit b(1,{});
    CHECK(b.restore(decode(bytes,3)) && b.snapshot()==a.snapshot());
    CHECK(a.step().empty() && b.step().empty());
    CHECK(!a.queue_position(1) && a.find(1)->due==5 && a.queue_load(0)==6);
    CHECK(a.queue_position(4)==QueuePosition{0,2,5,3,7});
    for (auto* t:{&a,&b}) {
        t->set_timetable({{{0,3,{0}}}});
        CHECK(t->find(1)->due==5 && t->find(2)->ready==0);
        CHECK(t->queue_position(4)==QueuePosition{0,2,5,3,6});
        CHECK(t->submit({5,0,1,1,0,5}));
    }
    auto frozen=a.freeze();
    CHECK(b.restore(decode(encode(b.snapshot()))));
    std::vector<Arrival> done;
    for (U32 i=2;i<20;++i) {
        auto x=a.step(),y=b.step();
        CHECK(std::ranges::equal(x,y) && a.snapshot()==b.snapshot());
        done.insert(done.end(),x.begin(),x.end());
    }
    CHECK(done==std::vector<Arrival>{{1,0,5,1,1},{5,2,7,1,1},{2,0,10,6,1},{3,0,10,6,1},{4,0,13,9,1}});
    CHECK(frozen.snapshot().journeys.size()==5 && !a.counts().total());
    // No old service data may survive a recycled frozen buffer.
    a.set_timetable({});
    a.freeze_into(frozen);
    CHECK(frozen.snapshot()==a.snapshot());
}

void exchange() {
    Transit t(2,{{0,1,{7,1}}});
    t.set_timetable({{{0,10,{0}}},earliest});
    CHECK(t.submit({1,0,1}) && t.submit({2,0,1}));
    CHECK(t.step().empty() && t.queue_position(2)->entry==10);
    const auto pristine=t.snapshot();
    const auto kept=t.freeze();
    Transit changed(3,{{2,1,{1,1}},{0,1,{2,1}}});
    changed.set_timetable({{{1,3,{2}}},earliest});
    CHECK(changed.plan(0,1,1)==Hop{1,3});
    CHECK(!t.exchange_network(changed));
    CHECK(t.queue_position(2)->entry==10);
    CHECK(t.exchange_network(changed,std::array<LinkId,1>{1}));
    CHECK(t.plan(0,1,1)==Hop{1,3} && changed.plan(0,1,1)==Hop{0,16});
    CHECK(t.find(1)->due==7 && t.find(1)->link==1);
    CHECK(t.find(2)->stage==Stage::pending && t.find(2)->ready==0);
    CHECK(t.step().empty() && t.queue_position(2)->entry==2);
    CHECK(t.step().empty() && t.find(2)->due==4);
    const auto full=t.snapshot();
    auto previous=t.freeze();
    t.change(1,{1,0});
    CHECK(!t.next_departure(1,2) && !t.plan(0,1,2).reachable());
    CHECK(previous.snapshot()==full && std::move(previous).snapshot()==full);
    CHECK(kept.snapshot()==pristine);
    CHECK(!t.plan(0,1,2).reachable());
    CHECK(t.submit({3,0,1}));
    CHECK(t.step().empty() && t.find(3)->stage==Stage::blocked);
    auto arrived=t.step();
    CHECK(arrived.size()==1 && arrived[0]==Arrival{2,0,4,2,1});
    t.change(1,{3,1});
    CHECK(t.plan(0,1,5)==Hop{1,3});
    CHECK(kept.snapshot()==pristine);
    CHECK(t.step().empty() && t.find(3)->due==8);
    CHECK(t.step().empty());
    arrived=t.step();
    CHECK(arrived.size()==1 && arrived[0]==Arrival{1,0,7,0,1});
    arrived=t.step();
    CHECK(arrived.size()==1 && arrived[0]==Arrival{3,3,8,2,1});
}

// Backward dynamic program over absolute ticks, without heaps, modular
// state labels, or graph precomputation. Exact through tick 31: a shortest
// simple route has at most 5 links, each costing at most 5 wait + 4 travel.
constexpr U32 nodes=6,horizon=84;
using Rows=std::array<std::array<Hop,nodes>,horizon+1>;
Rows reference(const std::vector<Link>& edges,const Timetable& table,NodeId target,RouteProfile profile) {
    Rows result{};
    std::array<std::array<Tick,nodes>,horizon+1> approach{};
    for (U32 n=horizon+1;n;) {
        const auto t=--n;
        auto& row=result[t];
        row[target]={no_link,0};
        for (LinkId i=0;i<edges.size();++i) {
            const auto& [from,to,p]=edges[i];
            if ((p.access&profile.access)==0 || p.capacity<profile.units) continue;
            U32 enter=t;
            bool service=false;
            for (const auto& l:table.lines) if (l.link==i) {
                service=true;
                while (std::find(l.offsets.begin(),l.offsets.end(),enter%l.period)==l.offsets.end()) ++enter;
            }
            const auto finish=enter+p.ticks;
            if (finish>horizon || !result[finish][to].reachable()) continue;
            auto elapsed=finish-t+result[finish][to].cost;
            auto walk=service?0:p.ticks+approach[finish][to];
            if (elapsed<row[from].cost || (elapsed==row[from].cost && walk<approach[t][from])) {
                row[from]={i,elapsed};
                approach[t][from]=walk;
            }
        }
    }
    return result;
}
void randomized() {
    std::mt19937 gen(1847);
    auto rnd=[&](U32 n){return static_cast<U32>(gen()%n);};
    U32 compressed=0;
    for (U32 trial=0;trial<18;++trial) {
        auto road=[&](){return Passage{1+rnd(4),rnd(6),rnd(4),rnd(8)};};
        std::vector<Link> edges;
        Timetable table{{},earliest};
        for (U32 i=0;i<20;++i) {
            edges.push_back({rnd(nodes),rnd(nodes),road()});
            if (i%3==0) {
                auto period=1+rnd(6);
                Departures line{i,period,{}};
                for (U32 j=0;j<period;++j) if (rnd(3)==0) line.offsets.push_back(j);
                if (line.offsets.empty()) line.offsets.push_back(rnd(period));
                table.lines.push_back(std::move(line));
            }
        }
        Transit fast(nodes,edges,2);
        fast.set_timetable(table);
        compressed+=fast.service_stats().stops>0;
        auto dense=edges;
        auto padded=table;
        for (U32 n=0;n<3;++n) {
            padded.lines.push_back({static_cast<LinkId>(dense.size()),1,{0}});
            dense.push_back({nodes,nodes,{1,1}});
        }
        Transit expanded(nodes+1,std::move(dense),2);
        expanded.set_timetable(std::move(padded));
        CHECK(!expanded.service_stats().stops && expanded.service_stats().phases);
        auto extra=edges;
        auto shifted=table;
        shifted.lines.push_back({static_cast<LinkId>(edges.size()),1009,{123}});
        extra.push_back({nodes,nodes,{1,1}});
        Transit general(nodes+1,std::move(extra),2);
        general.set_timetable(std::move(shifted));
        CHECK(fast.service_stats().phases && !general.service_stats().phases);
        for (U32 edit=0;edit<3;++edit) {
            for (NodeId target=0;target<nodes;++target) {
                const RouteProfile profile{1+rnd(3),1+rnd(3)};
                auto expect=reference(edges,table,target,profile);
                for (Tick at=0;at<32;++at) for (NodeId from=0;from<nodes;++from) {
                    CHECK(fast.plan(from,target,at,profile)==expect[at][from]);
                    CHECK(expanded.plan(from,target,at,profile)==expect[at][from]);
                    CHECK(general.plan(from,target,at,profile)==expect[at][from]);
                }
            }
            auto id=rnd(static_cast<U32>(edges.size()));
            auto p=road();
            edges[id].passage=p;
            fast.change(id,p);
            expanded.change(id,p);
            general.change(id,p);
        }
        const auto stats=fast.service_stats();
        CHECK(stats.builds && stats.evictions && stats.hits && stats.label_bytes<=(32u<<20));
        CHECK(general.service_stats().searches>0);
    }
    CHECK(compressed>0);
}

void forecasts() {
    // Independently execute the queue to exhaustion. Every prediction
    // taken after a missed service must agree with the actual admission.
    std::mt19937 rng(328);
    for (unsigned round=0;round<8;++round) {
        const U32 capacity=3+static_cast<U32>(rng()%13);
        Transit t(2,{{0,1,{1,capacity}}});
        t.set_timetable({{{0,13,{1,2,5,12}}}});
        for (TripId id=0;id<128;++id) {
            U32 size=round%2?1+static_cast<U32>(rng()%capacity):2;
            CHECK(t.submit({id,0,1,1,static_cast<U32>(rng()%4),size}));
        }
        CHECK(t.step().empty() && t.counts().queued==128);
        std::array<Tick,128> expected{};
        for (TripId id=0;id<128;++id) {
            auto p=t.queue_position(id);
            CHECK(p && p->entry && p->next==1);
            expected[id]=*p->entry;
        }
        std::vector<Admission> log;
        U32 received=0;
        for (Tick i=1;i<800 && t.counts().total();++i) {
            received+=static_cast<U32>(t.step(UINT32_MAX,&log).size());
            for (auto& a:log) CHECK(a.entered==expected[a.id] && a.entered==i);
        }
        CHECK(received==128);
    }
}
int main() { boundaries(); ties(); boarding(); exchange(); randomized(); forecasts(); }
