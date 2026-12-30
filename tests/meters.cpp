#include "check.hpp"
#include <meridian/meters.hpp>
#include <meridian/scheduled.hpp>
#include <algorithm>
#include <array>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
using I64=std::int64_t;
template<class Source>
std::string save(const Source& source) {
    std::ostringstream buffer(std::ios::binary);
    ArchiveWriter out(buffer,{7,15,21});
    source.write(out,5);
    out.finish();
    return buffer.str();
}
Meters read_meters(std::string bytes,U32 count) {
    std::istringstream input(bytes,std::ios::binary);
    ArchiveReader reader(input);
    auto result=Meters::read(reader,5,count);
    reader.finish();
    return result;
}

void limits() {
    Meters t;
    CHECK(!t.active() && !t.size() && !t.next() && t.apply({}));
    CHECK(t.advance(0).empty() && t.advance(17).empty());
    CHECK(read_meters(save(t),0).snapshot()==t.snapshot());
    THROWS_AS(std::out_of_range,t.at(0));
    THROWS_AS(std::out_of_range,t.due(0));
    THROWS_AS(std::out_of_range,t.advance(16));
    t.grow(6);
    CHECK(!t.due(5) && t.at(5)==Meter{});
    THROWS_AS(std::invalid_argument,t.grow(5));
    const auto original=t.snapshot();
    auto reject=[&](Meter wrong) {
        CHECK(!t.apply(std::array{MeterEdit{3,{},{2,5,1}},MeterEdit{0,{},wrong}}));
        CHECK(original==t.snapshot() && !t.active() && !t.next());
        auto bad=original;
        bad.rows[2]=wrong;
        CHECK(!t.restore(bad) && original==t.snapshot());
        THROWS_AS(std::invalid_argument,save(bad));
        THROWS_AS(std::invalid_argument,Meters(bad.rows,bad.now));
    };
    reject({1,2,-2});
    reject({1,1,1});
    reject({8,0,3});
    reject({0,10,0});
    reject({UINT64_MAX,0,-1}); // clock would overflow
    CHECK(!t.apply(std::array{MeterEdit{6,{},{}}}));
    CHECK(!t.apply(std::array{MeterEdit{3,{},{4,5,1}},MeterEdit{3,{},{1,9,1}}}));
    CHECK(!t.apply(std::array{MeterEdit{2,{1,1,0},{}}}));
    CHECK(t.apply(std::array{MeterEdit{5,{},{0,7,3}},MeterEdit{4,{},{12,0,-4}},
                             MeterEdit{0,{},{10,0,-3}},MeterEdit{1,{},{0,20,5}}}));
    CHECK(t.next()==20 && t.active()==4 && t.due(0)==21);
    CHECK(t.advance(19).empty() && t.at(5)==Meter{6,7,3} && t.at(0)==Meter{4,0,-3});
    THROWS_AS(std::out_of_range,t.advance(21));
    CHECK(t.now()==19 && t.next()==20);
    // Swap two deadline buckets while cancelling the other two records.
    CHECK(t.apply(std::array{MeterEdit{0,t.at(0),{4,0,-6}},MeterEdit{4,t.at(4),{4,0,-2}},
                             MeterEdit{1,t.at(1),{10,10,0}},MeterEdit{5,t.at(5),{6,6,0}}}));
    CHECK(t.active()==2 && t.next()==20 && t.due(4)==21 && t.due(0)==20);
    auto hits=t.advance(20);
    CHECK(hits.size()==1 && hits[0]==MeterHit{0,-6,0,2} && t.at(0)==Meter{});
    CHECK(t.apply(std::array{MeterEdit{0,{},{0,1,4}}}));
    CHECK(hits[0]==MeterHit{0,-6,0,2}); // still borrowed
    hits=t.advance(21);
    CHECK(hits.size()==2 && hits[0]==MeterHit{0,4,1,3} && hits[1]==MeterHit{4,-2,0,0});
    CHECK(!t.active() && !t.next() && t.advance(21).empty());
}

void extrema() {
    const std::array<Meter,4> values{{{UINT64_MAX,0,INT64_MIN},{0,UINT64_MAX,INT64_MAX},
                                     {0,UINT64_MAX,1},{UINT64_MAX,0,-1}}};
    Meters t(values);
    CHECK(save(t.snapshot())==save(t));
    CHECK(t.next()==2 && t.due(1)==3 && t.due(2)==UINT64_MAX);
    CHECK(t.advance(1).empty());
    CHECK(t.at(0).value==static_cast<U64>(INT64_MAX) && t.at(1).value==static_cast<U64>(INT64_MAX));
    t=read_meters(save(t),4);
    auto h=t.advance(2);
    CHECK(h.size()==1 && h[0]==MeterHit{0,INT64_MIN,0,1});
    h=t.advance(3);
    CHECK(h.size()==1 && h[0]==MeterHit{1,INT64_MAX,UINT64_MAX,INT64_MAX-1});
    CHECK(t.next()==UINT64_MAX && t.advance(UINT64_MAX-1).empty());
    CHECK(t.at(2).value==UINT64_MAX-1 && t.at(3).value==1);
    auto copy=read_meters(save(t),4);
    CHECK(copy.snapshot()==t.snapshot());
    auto both=t.advance(UINT64_MAX);
    CHECK(both.size()==2 && !both[0].unused && !both[1].unused);
    CHECK(!t.apply(std::array{MeterEdit{3,{},{1,2,1}}}));
    CHECK(t.apply(std::array{MeterEdit{3,{},{1,1,0}}}));
}

void images() {
    Meters a;
    a.grow(2073);
    auto empty=a.freeze();
    CHECK(a.apply(std::array{MeterEdit{2048,{},{1,90,3}},MeterEdit{136,{},{500,1,-3}},
                             MeterEdit{129,{},{70,3,-3}}}));
    CHECK(a.detached_bytes(empty)==8192);
    CHECK(a.advance(21).empty());
    auto old=a.freeze();
    auto want=a.snapshot();
    auto bytes=save(a);
    CHECK(save(want)==bytes);
    CHECK(a.advance(23).size()==1 && a.detached_bytes(old)==4096);
    CHECK(a.apply(std::array{MeterEdit{136,a.at(136),{7,77,3}}}));
    CHECK(old.snapshot()==want && save(old)==bytes && empty.snapshot().rows[136]==Meter{});
    THROWS_AS(ArchiveError,read_meters(bytes,2072));
    CHECK(read_meters(bytes,2073).snapshot()==want);
    CHECK(a.restore(want) && a.snapshot()==want && a.next()==23);
    // Well-formed container, impossible counter: a decreasing rate would
    // move the value away from the requested target.
    std::ostringstream out(std::ios::binary);
    ArchiveWriter writer(out,{1,1,1});
    writer.begin({5,1,36});
    writer.integer<Tick>(13);
    writer.integer<U32>(1);
    writer.array<U64>(std::array<U64,3>{0,1,UINT64_MAX});
    writer.end();
    writer.finish();
    THROWS_AS(ArchiveError,read_meters(out.str(),1));
}

void random_reference() {
    std::mt19937 rng(91);
    auto random=[&](U32 n){return static_cast<U32>(rng()%n);};
    constexpr U32 slots=223;
    std::vector<Meter> ref(slots);
    auto fresh=[&]() {
        const U64 value=random(1300);
        const I64 speed=1+random(45);
        switch (random(4)) {
            case 0: return Meter{value,value,0};
            case 1: if (value) return Meter{value,random(static_cast<U32>(value)),-speed};
                [[fallthrough]];
            default: return Meter{value,value+1+random(1200),speed};
        }
    };
    for (auto& row:ref) row=fresh();
    Meters jumped(ref),fine(ref);
    Tick now=0;
    for (U32 round=0;round<1024;++round) {
        const auto deadline=jumped.next();
        const auto end=std::min(now+1+random(31),deadline.value_or(UINT64_MAX));
        std::vector<MeterHit> expected;
        while (now<end) {
            ++now;
            for (U32 i=0;i<slots;++i) {
                auto& row=ref[i];
                if (!row.rate) continue;
                auto step=static_cast<I64>(row.value)+row.rate;
                const auto target=static_cast<I64>(row.target);
                const bool reached=row.rate>0?step>=target:step<=target;
                if (reached) {
                    CHECK(now==end);
                    const auto unused=step>target?step-target:target-step;
                    expected.push_back({i,row.rate,row.target,static_cast<U64>(unused)});
                    row.value=row.target;
                    row.rate=0;
                } else row.value=static_cast<U64>(step);
            }
            CHECK(std::ranges::equal(fine.advance(now),expected));
        }
        CHECK(std::ranges::equal(jumped.advance(now),expected));
        CHECK(jumped.snapshot()==MeterState{now,ref});
        CHECK(fine.snapshot()==jumped.snapshot());
        std::vector<MeterEdit> edits;
        for (U32 i=0;i<slots;++i) if (!random(18)) {
            const auto after=fresh();
            edits.push_back({i,ref[i],after});
            ref[i]=after;
        }
        CHECK(fine.apply(edits));
        std::shuffle(edits.begin(),edits.end(),rng);
        CHECK(jumped.apply(edits));
        if (round%31==0) jumped=read_meters(save(jumped),slots);
        if (round%3==0) jumped.repack(MeterLayout::deadline,128u<<(round%10));
        if (round%17==0) jumped.repack(MeterLayout::id);
        if (round%19==0) CHECK(save(fine)==save(jumped) && save(fine.snapshot())==save(jumped));
        CHECK(jumped.next()==fine.next() && jumped.active()==fine.active());
        for (U32 i=0;i<slots;++i) CHECK(jumped.at(i)==ref[i] && fine.due(i)==jumped.due(i));
    }
}
void branches() {
    const std::array<Meter,3> init{{{0,11,3},{80,0,-4},{90,90,0}}};
    Meters live(init,7);
    CHECK(live.next()==11);
    auto frozen=live.freeze();
    auto before=frozen.snapshot();
    auto worker=[frozen](WorkPermit&) {
        auto planned=frozen.branch();
        auto events=planned.advance(11);
        CHECK(events.size()==1 && events[0]==MeterHit{0,3,11,1});
        CHECK(planned.apply(std::array{MeterEdit{0,{11,11,0},{11,0,-1}}}));
        return planned;
    };
    ScheduledTask<Meters> timed(7,11,worker);
    CHECK(!timed.advance(8));
    CHECK(live.advance(10).empty() && live.at(1).value==68);
    auto staging=timed.advance(11);
    CHECK(staging && staging->now()==11);
    auto other=staging->snapshot();
    CHECK(!live.commit(*staging,10) && !live.commit(live,11));
    CHECK(other==staging->snapshot() && frozen.snapshot()==before);
    auto twin=frozen.branch();
    CHECK(twin.advance(11).size()==1);
    CHECK(!twin.commit(*staging,11)); // equal input does not confer ownership
    CHECK(live.commit(*staging,11));
    CHECK(live.snapshot()==other && live.next()==22 && staging->now()==10);
    CHECK(live.hits().size()==1 && live.hits()[0]==MeterHit{0,3,11,1});
    CHECK(!live.commit(twin,11) && !live.commit(*staging,11));
    CHECK(frozen.snapshot()==before && frozen.branch().snapshot()==before);

    for (unsigned reason=0;reason<7;++reason) {
        Meters original(init,7);
        auto base=original.freeze();
        auto next=base.branch();
        const std::array change{MeterEdit{2,{90,90,0},{90,91,1}}};
        if (reason==0) original.grow(6);
        if (reason==1) CHECK(original.apply(change));
        if (reason==2) CHECK(original.restore(base.snapshot()));
        if (reason==3) next.grow(5);
        if (reason==4) CHECK(next.apply(std::array{MeterEdit{1,init[1],{80,10,-3}}}));
        CHECK(next.advance(11).size()==1);
        if (reason==5) CHECK(next.advance(11).empty());
        if (reason==6) CHECK(original.advance(11).size()==1);
        auto a=original.snapshot(),b=next.snapshot();
        CHECK(!original.commit(next,11) && original.snapshot()==a && next.snapshot()==b);
    }
    // An invalid transaction on the original must not veto a valid result.
    Meters original(init,7);
    auto next=original.freeze().branch();
    CHECK(!original.apply(std::array{MeterEdit{0,{},{1,4,1}}}));
    CHECK(next.advance(11).size()==1 && original.commit(next,11));
}
void packed_buckets() {
    constexpr U32 count=50003;
    Meters m(std::vector<Meter>(count,{0,100,10}));
    CHECK(m.storage().deadlines==1 && m.storage().position_bytes>=4ULL*count);
    auto frozen=m.freeze();
    CHECK(m.advance(3).empty());
    std::vector<MeterEdit> edits;
    for (U32 id=0;id<count;++id) {
        if (id==7 || id==15) continue;
        const U64 goal=30+(id%11+1)*11;
        edits.push_back({id,{30,100,10},{30,goal,11}});
    }
    std::reverse(edits.begin(),edits.end());
    CHECK(m.apply(edits) && m.storage().deadlines==11);
    CHECK(m.active()==count && m.storage().bucket_bytes<8ULL*count);
    // Move everything away from the original deadline except two records.
    // This exercises swap removal and pruning after bulk rescheduling.
    edits.clear();
    for (U32 i=0;i<count;++i) if (i!=7 && i!=15 && m.due(i)==10)
        edits.push_back({i,m.at(i),{30,36,1}});
    CHECK(m.apply(edits));
    const auto saved=save(m);
    auto restored=read_meters(saved,count);
    U32 total=0;
    for (Tick end=4;end<=14;++end) {
        auto group=m.advance(end);
        CHECK(std::ranges::equal(group,restored.advance(end)));
        if (end==10) CHECK(group.size()==2 && group[0].id==7 && group[1].id==15);
        for (std::size_t j=1;j<group.size();++j) CHECK(group[j-1].id<group[j].id);
        total+=static_cast<U32>(group.size());
        const auto before=m.storage();
        m.release_idle();
        CHECK(m.storage().reserved_bytes()<=before.reserved_bytes());
        CHECK(std::ranges::equal(m.hits(),restored.hits()));
    }
    CHECK(total==count && m.active()==0 && m.storage().deadlines==0);
    CHECK(m.storage().bucket_bytes==0 && m.snapshot()==restored.snapshot());
    CHECK(frozen.branch().next()==10 && m.advance(15).empty());
    m.release_idle();
    CHECK(m.storage().scratch_bytes==0);
}
void packing() {
    Meters empty;
    {
        // The final entry of a complete 16-bit window and a partial tail.
        std::vector<Meter> counts(65537,{0,1,1});
        counts[0]={0,2,1};
        Meters wide(counts);
        wide.repack(MeterLayout::deadline,65536);
        CHECK(wide.at(0)==counts[0] && wide.snapshot().rows==counts);
        CHECK(wide.advance(1).size()==65536 && wide.advance(2).front().id==0);
    }
    empty.repack(MeterLayout::deadline);
    empty.repack(MeterLayout::id);
    THROWS_AS(std::invalid_argument,empty.repack(static_cast<MeterLayout>(111)));
    for (auto width:{0u,64u,257u,131072u})
        THROWS_AS(std::invalid_argument,empty.repack(MeterLayout::deadline,width));
    constexpr U32 n=128*256+17;
    std::vector<Meter> input(n);
    for (U32 i=0;i<n;++i) if (i%13!=0) input[i]={0,1+i%128,1};
    Meters scan(input,9),packed(input,9);
    const auto plain=packed.freeze();
    const auto canonical=save(plain);
    packed.repack(MeterLayout::deadline);
    auto ordered=packed.freeze();
    CHECK(packed.storage().layout_bytes>=n*2 && save(packed)==canonical &&
        ordered.snapshot()==plain.snapshot() && save(ordered)==canonical);
    packed.repack(MeterLayout::deadline);
    CHECK(!packed.detached_bytes(ordered));
    auto task=ordered.branch();
    CHECK(task.at(n-1)==packed.at(n-1));
    CHECK(std::ranges::equal(scan.advance(10),task.advance(10)));
    // The same first deadline touches hundreds of id pages and only a few
    // pages in the clustered fork. No edit or hit has changed its meaning.
    CHECK(task.detached_bytes(ordered)>0 && task.detached_bytes(ordered)<=5*4096);
    packed.repack(MeterLayout::id);
    CHECK(!packed.storage().layout_bytes && packed.commit(task,10));
    CHECK(std::ranges::equal(packed.hits(),scan.hits()));
    CHECK(packed.storage().layout_bytes && !task.storage().layout_bytes);
    const auto hits=packed.hits();
    const auto copied=std::vector<MeterHit>(hits.begin(),hits.end());
    packed.repack(MeterLayout::deadline,2048);
    CHECK(std::ranges::equal(hits,copied) && save(packed)==save(scan));
    packed.grow(n+1000);
    scan.grow(n+1000);
    const std::array edits{MeterEdit{n+998,{},{100,60,-3}},
        MeterEdit{4,scan.at(4),{0,12,2}},MeterEdit{0,{},{0,1,1}}};
    CHECK(packed.apply(edits) && scan.apply(edits));
    CHECK(!packed.apply(edits) && save(packed)==save(scan));
    for (Tick t=11;t<=138;++t) {
        CHECK(std::ranges::equal(scan.advance(t),packed.advance(t)));
        if (t==53) packed.repack(MeterLayout::deadline);
    }
    CHECK(scan.snapshot()==packed.snapshot() && save(plain)==canonical &&
          save(ordered)==canonical && save(packed)==save(scan));
    packed.repack(MeterLayout::deadline);
    CHECK(!packed.storage().layout_bytes);
    CHECK(packed.restore(ordered.snapshot()) && save(packed)==canonical);
}
int main() {packing();limits();extrema();images();random_reference();branches();packed_buckets();}
