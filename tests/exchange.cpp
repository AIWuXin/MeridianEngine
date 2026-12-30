#include "check.hpp"
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <random>

using namespace meridian;
using U32=std::uint32_t;

void fixed_cases() {
    Transit live(4,{{0,1,{7,2}}, {1,2,{5,1}}, {0,2,{19,1}}});
    CHECK(live.submit({101,0,2,1,0,2}));
    CHECK(live.submit({102,0,2,1,4,1}));
    CHECK(live.submit({103,3,2}));
    CHECK(live.step().empty());
    // A two-unit party cannot use the second edge or the narrow bypass.
    CHECK(live.find(101)->stage==Stage::blocked);
    CHECK(live.find(102)->stage==Stage::moving);
    live.change(1,{5,2});
    CHECK(live.submit({200,0,2,1,3,1}));
    CHECK(live.submit({201,0,2,1,3,1}));
    CHECK(live.step().empty());
    CHECK(live.find(101)->stage==Stage::moving);
    CHECK(live.find(103)->stage==Stage::blocked);
    CHECK(live.queue_size(0)==2);
    CHECK(live.submit({300,3,2}));
    const auto saved=live.snapshot();
    Transit draft(5,{{0,4,{1,2}},{4,2,{1,2}},{1,2,{1,2}},{3,2,{3,1}},{0,1,{1,0}}});
    CHECK(draft.prepare_routes());
    auto pristine=draft.snapshot();
    CHECK(!live.exchange_network(live));
    CHECK(!live.exchange_network(draft)); // occupied id has a new endpoint
    CHECK(!live.exchange_network(draft,std::array<LinkId,1>{4}));
    CHECK(!live.exchange_network(draft,std::array<LinkId,3>{no_link,2,no_link}));
    CHECK(!live.exchange_network(draft,std::array<LinkId,3>{4,2,1}));
    CHECK(!live.exchange_network(draft,std::array<LinkId,3>{4,99,no_link}));
    CHECK(live.snapshot()==saved && draft.snapshot()==pristine);
    Transit small(2,{});
    CHECK(!live.exchange_network(small));
    Transit active(5,{});
    CHECK(active.submit({99,0,2}));
    CHECK(!live.exchange_network(active));
    CHECK(active.step().empty() && !live.exchange_network(active));

    CHECK(live.exchange_network(draft,std::array<LinkId,3>{4,2,no_link}));
    CHECK(live.now()==2 && draft.now()==0 && !draft.counts().total());
    CHECK(draft.snapshot().links==saved.links && draft.queue_load(0)==0);
    CHECK(live.network().stats().indexed_profiles==1);
    CHECK(live.find(102)->link==4 && live.find(102)->due==7);
    CHECK(live.find(101)->link==4 && live.find(101)->due==8);
    CHECK(live.counts().pending==4 && live.counts().moving==2);
    CHECK(live.find(200)->ready==1 && live.find(103)->ready==0);
    Transit restored(1,{});
    CHECK(restored.restore(live.snapshot()));
    unsigned done=0;
    while (live.counts().total()) {
        CHECK(live.now()<30);
        auto a=live.step(3),b=restored.step(3);
        CHECK(std::ranges::equal(a,b) && live.snapshot()==restored.snapshot());
        for (auto item:a) {
            if (item.id==101) CHECK(item.finish==9 && item.waited==1);
            if (item.id==102) CHECK(item.finish==8);
            if (item.id==103) CHECK(item.waited==2);
            ++done;
        }
    }
    CHECK(done==6);
    Transit empty(5,{});
    CHECK(live.exchange_network(empty));
    CHECK(empty.network().links().size()==5 && !empty.counts().total());
}

void differential() {
    constexpr U32 n=22;
    std::mt19937 random(777);
    auto draw=[&](U32 maximum) { return static_cast<U32>(random()%maximum); };
    std::vector<Link> links;
    for (U32 i=0;i<n;++i) {
        links.push_back({i,(i+1)%n,{1+draw(6),1+draw(7)}});
        for (unsigned j=0;j<4;++j)
            links.push_back({i,draw(n),{draw(4)+1,draw(6),draw(4)}});
    }
    Transit live(n,links),baseline(n,links,256);
    const std::array profiles{RouteProfile{1,1},RouteProfile{1,2},RouteProfile{2,1},RouteProfile{2,2}};
    for (U32 tick=0;tick<440;++tick) {
        if (tick%11==4) {
            auto expected=baseline.snapshot();
            std::vector<LinkId> map(links.size());
            for (U32 i=0;i<map.size();++i) map[i]=i;
            std::shuffle(map.begin(),map.end(),random);
            std::vector<Link> next(links.size());
            for (U32 i=0;i<links.size();++i)
                next[map[i]]={links[i].from,links[i].to,{draw(6)+1,draw(8),draw(4)}};
            Transit draft(n,next,2);
            CHECK(draft.prepare_profiles(profiles));
            CHECK(live.exchange_network(draft,map));
            CHECK(draft.snapshot()==TransitState{0,n,links,{}});
            expected.links=next;
            for (auto& j:expected.journeys) {
                if (j.stage==Stage::moving) j.link=map[j.link];
                else { j.stage=Stage::pending; j.link=no_link; }
            }
            CHECK(baseline.restore(expected));
            CHECK(live.snapshot()==expected);
            links=std::move(next);
        }
        for (U32 k=0;k<7;++k) {
            Request q{Tick{tick*7+k}+(k%2?(1ULL<<45):0),draw(n),draw(n),draw(2)+1,draw(3),draw(2)+1};
            CHECK(live.submit(q) && baseline.submit(q));
        }
        std::vector<Admission> a,b;
        auto limit=draw(300);
        auto arrived=live.step(limit,&a);
        auto expected=baseline.step(limit,&b);
        CHECK(a==b && std::ranges::equal(arrived,expected));
        if (tick%13==0) CHECK(live.snapshot()==baseline.snapshot());
    }
}

// Switch between fully prepared routing configurations. This variant may
// never drop an existing queue solely because another edge got cheaper.
void alternate() {
    std::vector<Link> base{{0,1,{4,2}}, {1,3,{2,2}}, {0,2,{8,2}}, {2,3,{5,2}}};
    auto detour=base;
    detour[2].passage.ticks=1;
    detour[3].passage.ticks=1;
    Transit live(4,base),draft(4,detour);
    for (unsigned i=0;i<5;++i) CHECK(live.submit({i,0,3}));
    CHECK(live.step().empty() && live.queue_size(0)==3);
    auto old=live.snapshot();
    Transit small(3,{}),busy(4,detour);
    CHECK(busy.submit({1,2,3}));
    CHECK(!live.exchange_passages(live) && !live.exchange_passages(small));
    CHECK(!live.exchange_passages(busy));
    CHECK(busy.step().empty() && busy.step().size()==1 && !live.exchange_passages(busy));
    auto malformed=detour;
    malformed.back().from=1;
    Transit wrong(4,malformed),larger(5,detour),shorter(4,{base.front()});
    CHECK(!live.exchange_passages(wrong) && !live.exchange_passages(larger) &&
          !live.exchange_passages(shorter) && live.snapshot()==old);
    draft.set_timetable({{{0,4,{0,2}}},ServiceRouting::earliest});
    CHECK(draft.plan(0,3,1)==Hop{2,2});
    auto builds=draft.service_stats().builds;
    CHECK(live.exchange_passages(draft));
    CHECK(live.service_stats().builds==builds && live.plan(0,3,1)==Hop{2,2});
    CHECK(live.service_stats().builds==builds);
    CHECK(draft.now()==0 && draft.snapshot()==TransitState{0,4,base,{}});
    CHECK(live.now()==1 && live.queue_size(0)==3 && live.counts().moving==2);
    CHECK(live.submit({5,0,3}) && live.step().empty() && live.find(5)->link==2);
    CHECK(live.queue_size(0)==3 && live.find(0)->due==4);
    draft.change(0,{99,0});
    CHECK(live.exchange_passages(draft));
    CHECK(live.queue_size(0)==0 && live.counts().pending==3 && live.counts().moving==3);
    CHECK(live.find(0)->due==4 && live.find(3)->ready==0 && live.timetable().lines.empty());
    CHECK(live.step().empty());
    CHECK(live.find(2)->start==0 && live.find(2)->waited==2 && live.find(2)->link==2);
    CHECK(live.exchange_passages(draft) && live.queue_size(2)==1);
    CHECK(live.find(2)->due==10);
}

void changing_passages() {
    constexpr U32 n=27;
    std::mt19937 random(412);
    auto roll=[&](U32 count) {return static_cast<U32>(random()%count);};
    std::vector<Link> topology;
    for (U32 i=0;i<n;++i) {
        topology.push_back({i,(i+1)%n,{1+roll(7),1+roll(6)}});
        topology.push_back({i,roll(n),{1+roll(4),roll(5),roll(4)}});
    }
    Transit live(n,topology,8),other(n,topology,256);
    for (U32 tick=0;tick<240;++tick) {
        if (tick%7==1) {
            const auto first=live.snapshot();
            for (auto& link:topology)
                if (roll(3)==0) link.passage={roll(6)+1,roll(5),roll(4),roll(6)};
            Transit draft(n,topology,16);
            Timetable schedule;
            if (tick%3) schedule={{{0,5,{1,4}},{7,6,{3}}},
                tick%2?ServiceRouting::earliest:ServiceRouting::fixed_cost};
            draft.set_timetable(schedule);
            for (auto to:{1u,2u,3u}) static_cast<void>(draft.plan(0,to,tick));
            CHECK(live.exchange_passages(draft));
            CHECK(draft.snapshot()==TransitState{0,n,first.links,{},first.timetable});
            for (U32 i=0;i<topology.size();++i) other.change(i,topology[i].passage);
            other.set_timetable(schedule);
            CHECK(other.snapshot()==live.snapshot());
            for (U32 i=0;i<topology.size();++i) {
                CHECK(live.queue_load(i)==other.queue_load(i));
                CHECK(live.queue_size(i)==other.queue_size(i));
            }
        }
        for (U32 j=0;j<5;++j) {
            Request request{Tick{5*tick+j},roll(n),roll(n),1+roll(3),roll(3),1+roll(3)};
            CHECK(live.submit(request) && other.submit(request));
        }
        std::vector<Admission> a,b;
        const auto limit=roll(60);
        const auto arrived=live.step(limit,&a);
        const auto expected=other.step(limit,&b);
        CHECK(a==b && std::ranges::equal(arrived,expected));
        CHECK(live.snapshot()==other.snapshot());
        if (tick%67==2) CHECK(other.restore(live.snapshot()));
    }
}
int main() { fixed_cases(); differential(); alternate(); changing_passages(); }
