#include "check.hpp"
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <random>
#include <stdexcept>

using namespace meridian;

void crossing() {
    Transit t(3, {{0, 2, {3, 1}}, {0, 1, {3, 1}}, {1, 2, {1, 1}}});
    CHECK(t.submit({7,0,2,1,5}));
    CHECK(t.submit({9,0,2,1,0}));
    CHECK(t.submit({3,0,2,1,5}));
    CHECK(!t.submit({3,0,1}));
    CHECK(!t.submit({15,0,8}));
    CHECK(!t.submit({15,0,1,0}));
    CHECK(t.step().empty());
    CHECK(t.find(9)->link == 0 && t.find(9)->stage == Stage::moving);
    CHECK(t.queue_size(0) == 2);
    t.change(0, {1,0});
    CHECK(t.queue_size(0) == 0 && t.counts().pending == 2);
    CHECK(t.step().empty());
    CHECK(t.find(3)->link == 1 && t.find(3)->stage == Stage::moving);
    CHECK(t.find(7)->stage == Stage::queued);
    CHECK(t.find(9)->due == 3);
    CHECK(t.step().empty());
    auto frozen=t.freeze();
    const auto image = t.snapshot();
    auto bad = image;
    bad.journeys[0].waited = UINT64_MAX;
    CHECK(!t.restore(bad) && t.snapshot() == image);
    bad = image;
    bad.journeys.push_back(bad.journeys[0]);
    CHECK(!t.restore(bad) && t.snapshot() == image);
    CHECK(t.restore(image));
    const auto first = t.step();
    CHECK(first.size() == 1 && first[0] == Arrival{9,0,3,0,1});
    CHECK(!t.find(9));
    CHECK(t.step().empty());
    auto second = t.step();
    CHECK(second.size() == 1 && second[0] == Arrival{3,0,5,1,2});
    auto last = t.step();
    CHECK(last.size() == 1 && last[0] == Arrival{7,0,6,2,2});
    CHECK(!t.counts().total() && frozen.snapshot()==image);
}

void blocked() {
    Transit t(2, {{0,1,{1,1,1}}});
    CHECK(t.submit({0,0,1,2}));
    CHECK(t.submit({1,0,0}));
    CHECK(t.step(0).empty());
    CHECK(t.counts().pending == 2);
    CHECK(t.step(1).empty());
    CHECK(t.counts().blocked == 1);
    auto zero = t.step();
    CHECK(zero.size() == 1 && zero[0] == Arrival{1,0,2,2,0});
    CHECK(t.restore(t.snapshot()));
    t.change(0, {1,1,2});
    CHECK(t.step().empty());
    CHECK(t.step().front() == Arrival{0,0,4,3,1});
}

void replay(bool weighted) {
    using U32 = std::uint32_t;
    std::vector<Link> links;
    for (U32 i = 0; i < 10; ++i) {
        links.push_back({i, (i + 1) % 10, {1,3}});
        links.push_back({i, (i + 4) % 10, {2,2}});
    }
    Transit a(10, links, 11), b(10, links, 1);
    std::mt19937 gen(109);
    auto rnd = [&](U32 n) { return static_cast<U32>(gen() % n); };
    TripId submitted = 0, completed = 0;
    for (U32 tick = 0; tick < 1300; ++tick) {
        if (tick < 350) {
            const LinkId id = rnd(20);
            const Passage p{1+rnd(5), rnd(4), 1+rnd(3), rnd(4)};
            a.change(id,p); b.change(id,p);
            std::vector<Request> batch;
            for (U32 r = 0; r < 6; ++r)
                batch.push_back({++submitted, rnd(10), rnd(10), 1+rnd(3), rnd(4), weighted?1+rnd(4):1});
            for (auto r : batch) CHECK(a.submit(r));
            std::reverse(batch.begin(), batch.end());
            for (auto r : batch) CHECK(b.submit(r));
        } else if (tick == 350) {
            for (LinkId id = 0; id < links.size(); ++id) {
                a.change(id,{1,20}); b.change(id,{1,20});
            }
        }
        const auto budget = tick < 350 ? rnd(18) : 256;
        auto x = a.step(budget);
        auto y = b.step(budget);
        CHECK(std::equal(x.begin(), x.end(), y.begin(), y.end()));
        completed += x.size();
        CHECK(a.counts().total() == submitted - completed);
        if (tick % 19 == 0) {
            auto image = a.snapshot();
            CHECK(image == b.snapshot());
            std::vector<Journey> live(1);
            b.copy_journeys(live);
            CHECK(live==image.journeys);
            std::shuffle(image.journeys.begin(),image.journeys.end(),gen);
            CHECK(b.restore(std::move(image)));
        }
    }
    CHECK(submitted == completed);
}
void invalid_images() {
    Transit t(3,{{0,1,{2,1}},{1,2,{3,1}},{0,0,{1,3}}});
    CHECK(t.submit({7,0,2}));
    CHECK(t.restore(t.snapshot()));  // Submission at the current boundary.
    CHECK(t.step().empty());
    const auto original=t.snapshot();
    auto reject=[&](auto edit) {
        auto altered=original;
        edit(altered,altered.journeys[0]);
        CHECK(!t.restore(std::move(altered)) && t.snapshot()==original);
    };
    reject([](auto& s,auto&) {s.now=UINT64_MAX;});
    reject([](auto&,auto& j) {j.stage=static_cast<Stage>(32);});
    reject([](auto&,auto& j) {j.link=2;});
    reject([](auto&,auto& j) {j.request.origin=j.request.destination;});
    reject([](auto& s,auto& j) {
        j.stage=Stage::queued; j.hops=0; j.due=0;
        j.ready=j.start=s.now;
    });
    reject([](auto& s,auto& j) {
        j.stage=Stage::pending; j.link=no_link; j.due=0;
        j.node=1; j.ready=Tick{UINT32_MAX}+1; s.now=j.ready+1;
    });
    reject([](auto& s,auto& j) {
        j.stage=Stage::pending; j.link=no_link; j.due=0;
        j.node=j.request.destination; j.ready=1; s.now=2;
    });
    auto altered=original;
    altered.links[0].passage={4,0}; // A later closure must preserve entry time.
    CHECK(t.restore(altered) && t.find(7)->due==2);
    CHECK(t.step().empty() && t.step().empty());
    CHECK(t.find(7)->link==1 && t.find(7)->due==5);
    Transit::Frozen buffer;
    t.freeze_into(buffer);
    CHECK(buffer.snapshot()==t.snapshot());
    for (int i=0;i<3;++i) static_cast<void>(t.step());
    CHECK(!t.counts().total() && !buffer.snapshot().journeys.empty());
    t.freeze_into(buffer);
    CHECK(buffer.snapshot()==t.snapshot());
    CHECK(t.submit({7,0,1}));
    t.freeze_into(buffer);
    CHECK(buffer.snapshot()==t.snapshot());
}
void simultaneous() {
    for (unsigned cap=1;cap<=9;++cap) {
        std::vector<Link> graph{{0,1,{1,8}},{1,2,{1,cap}},{2,3,{2,3}}};
        Transit fast(4,graph),budgeted(4,graph);
        for (auto* t:{&fast,&budgeted}) {
            for (unsigned i=0;i<8;++i)
                CHECK(t->submit({i,0,i==0?1u:3u,1,i+1}));
            CHECK(t->step().empty());
            CHECK(t->submit({8,1,3,1,0}));
        }
        // 8 arrivals and a new caller, but one journey terminates here.
        // One path uses direct decisions and the other stages a full queue.
        for (unsigned tick=1;tick<30;++tick) {
            auto a=fast.step();
            auto b=budgeted.step(tick==1?8u:UINT32_MAX);
            CHECK(std::equal(a.begin(),a.end(),b.begin(),b.end()));
            CHECK(fast.snapshot()==budgeted.snapshot());
            if (tick==1) CHECK(fast.find(8)->stage==Stage::moving);
        }
        CHECK(!fast.counts().total());
    }
}
void loads() {
    Transit t(3,{{0,1,{2,5}},{1,2,{1,5}},{0,2,{7,2}}});
    const std::array<RouteProfile,4> profiles{{{1,1},{1,2},{1,3},{1,6}}};
    CHECK(t.prepare_profiles(profiles,std::array<LinkId,2>{0,2}));
    CHECK(!t.submit({11,0,1,1,0,0}));
    CHECK(t.submit({1,0,2,1,0,3}));
    CHECK(t.submit({2,0,2,1,0,3}));
    CHECK(t.submit({3,0,2,1,0,2}));
    CHECK(t.submit({4,0,2,1,0,6}));
    CHECK(t.step().empty());
    CHECK(t.find(1)->stage==Stage::moving && t.counts().blocked==1);
    // Capacity remaining is two, but request 3 cannot jump the line.
    CHECK(t.queue_size(0)==2 && t.queue_load(0)==5 && t.find(3)->stage==Stage::queued);
    const auto image=t.snapshot();
    auto changed=image;
    changed.journeys[1].request.units=6;
    CHECK(!t.restore(changed) && t.snapshot()==image);
    t.change(0,{4,2});
    CHECK(t.counts().pending==1 && t.queue_load(0)==2);
    CHECK(t.find(1)->due==2 && t.find(2)->stage==Stage::pending);
    CHECK(t.step().empty() && t.find(2)->stage==Stage::blocked);
    CHECK(t.find(3)->due==5 && t.find(1)->due==2);
    t.change(2,{7,3});
    CHECK(t.find(2)->stage==Stage::pending && t.find(4)->stage==Stage::blocked);
    CHECK(t.step().empty());
    CHECK(t.find(2)->link==2 && t.find(1)->link==1);
    t.change(2,{7,6});
    CHECK(t.find(4)->stage==Stage::pending);
    CHECK(t.restore(t.snapshot()));
    CHECK(t.network().stats().indexed_profiles==4);
    unsigned arrivals=0;
    for (unsigned i=0;i<12;++i) arrivals+=static_cast<unsigned>(t.step().size());
    CHECK(arrivals==4 && !t.counts().total());
    Transit huge(2,{{0,1,{1,UINT32_MAX}}});
    for (unsigned id=1;id<=3;++id) CHECK(huge.submit({id,0,1,1,1,UINT32_MAX}));
    CHECK(huge.step().empty() && huge.queue_load(0)==2ULL*UINT32_MAX);
    CHECK(huge.step().size()==1 && huge.queue_load(0)==UINT32_MAX);
    CHECK(huge.step().size()==1 && huge.queue_load(0)==0);
    CHECK(huge.step().size()==1 && huge.counts().total()==0);
}
void sparse_ids() {
    Transit t(2,{{0,1,{1,1024}}});
    std::vector<TripId> ids{0,255,256,65535,65536,UINT64_MAX,UINT64_MAX-1,UINT64_C(1)<<48};
    for (unsigned i=0;i<1024;++i) CHECK(t.submit({700u+i,0,1}));
    CHECK(t.step().empty() && t.step().size()==1024);
    for (unsigned pass=0;pass<5;++pass) {
        for (auto id:ids) {
            CHECK(t.submit({id,0,1}));
            CHECK(!t.submit({id,0,1}) && t.find(id)->request.id==id);
        }
        auto snap=t.snapshot();
        CHECK(snap.journeys.size()==ids.size());
        CHECK(t.step().empty() && t.step().size()==ids.size());
        for (auto id:ids) CHECK(!t.find(id));
        CHECK(t.snapshot().journeys.empty());
    }
}
void admit() {
    std::vector<Admission> out(12);
    Transit a(4,{{0,1,{1,3}},{1,2,{2,2}},{3,2,{3,3}}});
    CHECK(a.submit({22,0,2,1,0,2}) && a.submit({7,0,2,1,0,2}) && a.submit({2,3,2}));
    CHECK(a.step(UINT32_MAX,&out).empty());
    CHECK(out==std::vector<Admission>{{2,2,1,0,3},{7,0,2,0,1}});
    CHECK(a.find(22)->stage==Stage::queued);
    const auto before=a.snapshot();
    a.reserve_capacity(8192);
    a.reserve_capacity(0);
    CHECK(a.snapshot()==before && a.find(22)->stage==Stage::queued);
    Transit b(1,{});
    b.reserve_capacity(1000);
    CHECK(b.restore(a.snapshot()));
    CHECK(a.step(UINT32_MAX,&out).empty() && b.step().empty());
    CHECK(a.snapshot()==b.snapshot());
    CHECK(out==std::vector<Admission>{{7,1,2,1,3},{22,0,2,1,2}});
    a.change(1,{4,0});
    CHECK(a.step(UINT32_MAX,&out).empty() && out.empty());
    CHECK(a.step(UINT32_MAX,&out).size()==2 && out.empty());
    a.change(1,{4,3});
    CHECK(a.step(0,&out).empty() && out.empty());
    CHECK(a.step(1,&out).empty());
    CHECK(out==std::vector<Admission>{{22,1,2,5,9}});
}
void selective() {
    const std::vector<Link> graph{{0,1,{1,5}},{1,2,{1,2}},{2,3,{2,5}},{3,4,{1,2}}};
    Transit full(5,graph),part(5,graph),silent(5,graph);
    for (unsigned i=0;i<150;++i)
        for (auto* network:{&full,&part,&silent})
            CHECK(network->submit({317-i,i%3,4,1,i%7,1+i%2}));
    auto start=part.snapshot();
    std::vector<Admission> all,selected(2);
    std::array<std::uint8_t,4> mask{1,0,1,0};
    THROWS_AS(std::invalid_argument,part.step(2,&selected,std::span{mask}.first<2>()));
    THROWS_AS(std::invalid_argument,part.step(2,nullptr,mask));
    CHECK(part.snapshot()==start && selected.size()==2);
    std::size_t found=0;
    for (unsigned i=0;i<256;++i) {
        for (auto* network:{&full,&part,&silent}) {
            if (i==12) network->change(1,{1,0});
            if (i==18) network->change(1,{1,2});
        }
        mask[1]=i%7?0:255;
        mask[2]=i%3?5:0;
        const auto a=full.step(23,&all);
        const auto b=part.step(23,&selected,mask);
        const auto c=silent.step(23);
        CHECK(std::equal(a.begin(),a.end(),b.begin(),b.end()) &&
              std::equal(a.begin(),a.end(),c.begin(),c.end()));
        std::erase_if(all,[&](const auto& entry){return !mask.at(entry.link);});
        CHECK(all==selected);
        found+=selected.size();
        CHECK(full.snapshot()==part.snapshot() && part.snapshot()==silent.snapshot());
    }
    CHECK(found>50 && !part.counts().total());
}
void ordered_copy() {
    Transit t(2,{{0,1,{3,111}}});
    std::vector<Journey> copy(7);
    std::mt19937 engine(482);
    for (unsigned pass=0;pass<7;++pass) {
        std::vector<TripId> ids;
        for (unsigned i=0;i<961;++i) ids.push_back(i+i/193*256);
        if (pass%2) ids.insert(ids.end(),{65535,65536,UINT64_MAX,UINT64_C(1)<<44});
        std::shuffle(ids.begin(),ids.end(),engine);
        for (auto id:ids) CHECK(t.submit({id,0,1}));
        do {
            t.copy_journeys(copy);
            CHECK(copy==t.snapshot().journeys);
            static_cast<void>(t.step());
        } while (t.counts().total());
        t.copy_journeys(copy);
        CHECK(copy.empty());
    }
}
void borrowed() {
    Transit t(2,{{0,1,{2,5100}}});
    t.reserve_capacity(102400);
    std::vector<const Journey*> ptrs;
    std::vector<Journey> copy;
    auto compare=[&] {
        t.journey_refs(ptrs);
        t.copy_journeys(copy);
        CHECK(ptrs.size()==copy.size() && copy==t.snapshot().journeys);
        for (unsigned i=0;i<copy.size();++i)
            CHECK(ptrs[i]==t.find(copy[i].request.id) && *ptrs[i]==copy[i]);
    };
    for (unsigned phase=0;phase<3;++phase) {
        for (unsigned i=0;i<30001;++i) CHECK(t.submit({(i*7919ULL)%102400,0,1}));
        if (phase==1) {
            CHECK(t.submit({103000,0,1}) && t.submit({UINT64_MAX,0,1}));
            t.reserve_capacity(105000);
            CHECK(!t.submit({103000,0,1}));
        }
        compare();
        CHECK(t.restore(t.snapshot()));
        do {
            static_cast<void>(t.step());
            compare();
        } while (t.counts().total());
    }
}
int main() { borrowed(); ordered_copy(); selective(); admit(); sparse_ids(); loads(); simultaneous(); invalid_images(); crossing(); blocked(); replay(false); replay(true); }
