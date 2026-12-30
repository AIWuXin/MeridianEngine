#include "check.hpp"
#include <meridian/transit.hpp>

#include <algorithm>
#include <stdexcept>

using namespace meridian;

namespace {
using U32=std::uint32_t;
constexpr Tick last=UINT64_MAX-UINT32_MAX+1;

void exact() {
    Transit t(3,{{0,1,{7,2}},{1,2,{1,1}}});
    CHECK(t.next_action()==UINT64_MAX && t.skip_to(100));
    CHECK(!t.skip_to(99) && t.now()==100);
    t.set_timetable({{{0,10,{2,8}},{1,100,{11}}}});
    CHECK(t.submit({0,0,2}) && t.submit({1,0,2}) && t.submit({2,0,2}));
    CHECK(t.next_action()==100 && !t.skip_to(101));
    CHECK(t.step(0).empty() && t.next_action()==101);
    CHECK(t.step().empty() && t.next_action()==102 && !t.skip_to(103));
    std::vector<Admission> a;
    CHECK(t.step(UINT32_MAX,&a).empty() && a.size()==2 && t.next_action()==108);
    const auto mid=t.snapshot();
    CHECK(t.skip_to(106) && t.next_action()==108 && t.skip_to(108));
    CHECK(t.step().empty() && t.next_action()==109);
    CHECK(t.step().empty() && t.next_action()==111);
    CHECK(t.skip_to(111) && t.step().empty() && t.next_action()==112);
    CHECK(t.step().front().id==0 && t.next_action()==115);
    CHECK(t.skip_to(115) && t.step().empty() && t.next_action()==211);
    CHECK(t.skip_to(211) && t.step().empty());
    CHECK(t.step().front().id==1 && t.next_action()==311);
    t.set_timetable({});
    CHECK(t.next_action()==213 && t.step().empty());
    CHECK(t.step().front()==Arrival{2,100,214,106,2});
    CHECK(t.next_action()==UINT64_MAX);
    CHECK(t.restore(mid) && t.next_action()==108);
    t.change(0,{8,0});
    CHECK(t.next_action()==103 && t.step().empty() && t.counts().blocked==1);
    CHECK(t.next_action()==109 && t.skip_to(107));
    t.change(0,{8,1});
    CHECK(t.next_action()==107 && !t.skip_to(108));
    CHECK(t.step().empty() && t.next_action()==108);
    Transit isolated(2,{});
    CHECK(isolated.submit({4,0,1}) && isolated.step().empty());
    CHECK(isolated.next_action()==UINT64_MAX && isolated.skip_to(60'000));
    Transit bridge(2,{{0,1,{1,1}}});
    CHECK(isolated.exchange_network(bridge) && isolated.next_action()==60'000);
    CHECK(isolated.step().empty());
    CHECK(isolated.step().front()==Arrival{4,0,60'001,60'000,1});
    CHECK(!isolated.skip_to(last+1) && isolated.now()==60'002);
    CHECK(isolated.skip_to(last-1) && isolated.step().empty() && isolated.now()==last);
    CHECK(isolated.skip_to(last) && !isolated.skip_to(UINT64_MAX));
    THROWS_AS(std::overflow_error,isolated.step());
}

void collisions() {
    Transit t(2,{{0,1,{8,1}}});
    CHECK(t.submit({1,0,1}) && t.step().empty());
    t.change(0,{15,1});
    CHECK(t.submit({2,0,1}) && t.step().empty());
    CHECK(t.next_action()==8 && t.skip_to(8));
    // At restore, two active journeys differ by exactly one wheel.
    auto state=t.snapshot();
    Transit second(1,{});
    CHECK(second.restore(state) && second.next_action()==8);
    CHECK(second.step().front().id==1 && second.next_action()==16);
    // A short admission enters the very same exit cohort as a distant trip.
    second.change(0,{7,1});
    CHECK(second.submit({7,0,1}) && second.step().empty());
    CHECK(second.skip_to(16) && !second.skip_to(17));
    const auto group=second.step();
    CHECK(group.size()==2 && group[0].id==2 && group[1].id==7);
    CHECK(second.next_action()==UINT64_MAX);
    second.change(0,{UINT32_MAX,1});
    CHECK(second.submit({11,0,1}) && second.step().empty());
    const Tick future=17+Tick{UINT32_MAX};
    CHECK(second.next_action()==future && second.skip_to(future-2));
    second.change(0,{2,1});
    CHECK(second.submit({13,0,1}) && second.step().empty());
    CHECK(second.skip_to(future) && second.step().size()==2 && !second.counts().total());
    // Near and far occupations can disagree in the low three bits.
    CHECK(t.step().front().id==1);
    t.change(0,{3,1});
    CHECK(t.submit({8,0,1}) && t.step().empty());
    CHECK(!t.skip_to(16) && t.skip_to(12) && t.step().front().id==8);
    CHECK(t.skip_to(16) && t.step().front().id==2);
}

void compare(U32 seed,ServiceRouting policy) {
    std::vector<Link> links;
    for (U32 i=0;i<12;++i) {
        links.push_back({i,(i+1)%12,{5+i,3}});
        links.push_back({i,(i+11)%12,{4+i,2}});
    }
    Transit a(12,links),b(12,links);
    Timetable gates{{{2,37,{1,7,23}},{6,59,{0}},{11,15,{0,7}},{18,17,{4,8}}},policy};
    std::vector<Admission> visits,other;
    Tick skipped=0;
    for (U32 i=0;i<2500;++i) {
        const auto r=draw(seed,i,9,0);
        const bool external=i%37==0 || i%113==0 || i%107==0 || i%211==0;
        const bool wake=external || b.next_action()==i;
        auto input=[&](Transit& t) {
            if (i%107==0) t.set_timetable(i%321==107?Timetable{}:gates);
            if (i%113==0) t.change(3,{12,i%226?2u:0u});
            if (i%37==0) for (U32 j=0;j<4;++j) {
                const auto from=static_cast<U32>((r+j)%12);
                const auto to=static_cast<U32>((r>>16)%12);
                CHECK(t.submit({r^j,from,to,UINT32_MAX,j%2,1+j%3}));
            }
        };
        CHECK(b.next_action()>=i);
        if (wake) {
            CHECK(b.skip_to(i));
            CHECK(a.snapshot()==b.snapshot());
            input(b);
            if (i%211==0) CHECK(b.restore(b.snapshot()));
        }
        input(a);
        auto limit=static_cast<U32>(r%6);
        auto group=a.step(limit,&visits);
        if (wake) {
            auto sparse=b.step(limit,&other);
            CHECK(std::ranges::equal(group,sparse) && visits==other);
            CHECK(a.snapshot()==b.snapshot() && a.next_action()==b.next_action());
            auto action=b.next_action();
            if (action<last) CHECK(!b.skip_to(action+1) && b.now()==i+1);
        } else {
            CHECK(group.empty() && visits.empty());
            ++skipped;
        }
    }
    CHECK(skipped>100 && b.skip_to(a.now()) && a.snapshot()==b.snapshot());
}
}
int main() {
    exact();
    collisions();
    for (auto policy:{ServiceRouting::fixed_cost,ServiceRouting::earliest}) {
        compare(123,policy);
        compare(789,policy);
    }
}
