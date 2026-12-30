#include "check.hpp"
#include "access_oracle.hpp"
#include <meridian/access_flow.hpp>
#include <algorithm>
#include <array>
#include <future>
#include <limits>
#include <numeric>
#include <random>
#include <stdexcept>
#include <tuple>

namespace {
using namespace meridian::planet;
using namespace access_test;
using U32=std::uint32_t;
using Quotas=std::vector<U32>;

void single(AccessFlow& f,CellIndex i,TravelCell c,U32 cap) {
    CHECK(f.apply(std::array{FlowEdit{{i,f.field().cells()[i],c},f.quota()[i],cap}}));
}
void basics() {
    auto grid=Lattice::rectangle(5,1);
    Cells cells(5);
    cells[0].terminal=cells[4].terminal=true;
    THROWS_AS(std::invalid_argument,AccessFlow(grid,cells,{1},8));
    AccessFlow f(grid,cells,Quotas(5,1),0);
    CHECK(!f.submit(0,2) && f.next_action()==UINT64_MAX);
    f.grow(16);
    CHECK(f.slots()==16 && f.storage_bytes()>16*sizeof(Visit));
    THROWS_AS(std::invalid_argument,f.grow(15));
    THROWS_AS(std::out_of_range,f.queue_size(5));
    CHECK(!f.submit(16,2) && !f.submit(0,5) && !f.find(UINT32_MAX));
    CHECK(f.submit(9,2) && f.submit(6,2) && f.submit(8,2));
    CHECK(!f.submit(9,0) && !f.skip_to(1));
    CHECK(f.next_action()==0 && f.counts()==AccessTraffic{3,0,0,0});
    CHECK(f.step().empty() && f.counts()==AccessTraffic{0,2,1,0});
    CHECK(f.find(6)->to==1 && f.queue_size(2)==2);
    single(f,1,{0,false},1);
    CHECK(f.find(6)->to==1 && f.find(6)->due==1);
    CHECK(f.submit(1,2)); // Even the smaller id cannot cut an older queue.
    CHECK(f.step().empty() && f.counts()==AccessTraffic{0,3,1,1});
    CHECK(f.queue_size(2)==2 && f.queue_size(1)==1);
    CHECK(f.find(6)->cell==1 && f.find(8)->to==3 && f.find(8)->waited==1);
    CHECK(f.step().empty() && f.find(9)->to==3);
    // The right terminal suspends service. Arrivals keep their age.
    single(f,4,{1,true},0);
    CHECK(f.step().empty() && f.find(1)->to==3);
    CHECK(f.step().empty() && f.step().empty());
    CHECK(f.counts()==AccessTraffic{0,4,0,4} && f.next_action()==UINT64_MAX);
    CHECK(f.skip_to(1'000'000) && !f.skip_to(999'999) && !f.skip_to(UINT64_MAX));
    single(f,4,{1,true},2);
    single(f,1,{1,false},1);
    CHECK(f.counts().stalled==0 && f.next_action()==f.now());
    auto first=f.step();
    CHECK(std::ranges::equal(first,std::array{Served{8,4,0,1'000'000,999'998},
        Served{9,4,0,1'000'000,999'998}}));
    auto second=f.step();
    CHECK(std::ranges::equal(second,std::array{Served{1,4,1,1'000'001,999'998},
        Served{6,0,0,1'000'001,999'999}}));
    CHECK(!f.counts().total() && !f.find(9));
    CHECK(f.submit(9,0) && f.step().front().id==9);
}

void deadlines() {
    // Colliding low clock bits must not confuse a short hop with a long
    // hop in the heap. All three become serviceable at the original times.
    auto grid=Lattice::rectangle(3,1);
    AccessFlow f(grid,{{1,false},{1,true},{65,false}},Quotas(3,2),50'000);
    CHECK(f.submit(1,0) && f.submit(49'999,2) && f.step().empty());
    CHECK(f.next_action()==1 && !f.skip_to(33) && f.step().front().id==1);
    CHECK(f.next_action()==33 && f.skip_to(32));
    CHECK(f.submit(35'000,0) && f.step().empty() && f.now()==33);
    CHECK(f.restore(f.snapshot()) && f.next_action()==33);
    CHECK(std::ranges::equal(f.step(),std::array{Served{35'000,1,32,33,0},
        Served{49'999,1,0,33,0}}));
    single(f,0,{UINT32_MAX,false},1);
    single(f,1,{UINT32_MAX,true},1);
    CHECK(f.submit(1,0) && f.step().empty());
    CHECK(f.next_action()==34ULL+UINT32_MAX && f.skip_to(f.next_action()));
    CHECK(f.step().front().waited==0);
    CHECK(f.skip_to(UINT64_MAX-2) && f.submit(0,0));
    const auto old=f.snapshot();
    THROWS_AS(std::overflow_error,f.step());
    CHECK(f.snapshot().visits==old.visits && f.now()==old.now);
    single(f,0,{1,true},1);
    CHECK(f.step().front().terminal==0 && !f.submit(0,2));
    THROWS_AS(std::overflow_error,f.step());
}

// An intentionally eager model. Rebuild all labels after every edit. Scan
// the entire roster, sort all waiters by (cell, ready time, id), and grant
// quotas in that order. No linked queues, wheel, heap, repair or wake sets.
struct Reference {
    Lattice grid;
    Cells cells;
    Quotas quota;
    Answers best;
    std::vector<Visit> trips;
    U64 now=0;
    AccessTraffic counts() const {
        AccessTraffic out{};
        for (auto& item:trips) if (item.id!=UINT32_MAX) {
            if (item.stage==VisitStage::pending) ++out.pending;
            else if (item.stage==VisitStage::moving) ++out.moving;
            else {
                ++out.queued;
                if (!quota[item.cell] || !best[item.cell].reachable()) ++out.stalled;
            }
        }
        return out;
    }
    U64 next() const {
        U64 when=UINT64_MAX;
        for (auto& item:trips) if (item.id!=UINT32_MAX) {
            if (item.stage==VisitStage::moving) when=std::min(when,item.due);
            else if (item.stage==VisitStage::pending ||
                     (quota[item.cell] && best[item.cell].reachable())) return now;
        }
        return when;
    }
    std::vector<Served> step() {
        std::vector<U32> ready;
        std::vector<Served> served;
        auto remaining=quota;
        for (auto& t:trips) if (t.id!=UINT32_MAX) {
            if (t.stage==VisitStage::moving) {
                if (t.due>now) continue;
                t.cell=t.to;
                t.to=no_cell;
                t.entered=t.due=0;
                t.ready=now;
            }
            t.stage=VisitStage::queued;
            if (best[t.cell].reachable()) ready.push_back(t.id);
        }
        std::sort(ready.begin(),ready.end(),[&](U32 a,U32 b){
            auto& x=trips[a]; auto& y=trips[b];
            return std::tie(x.cell,x.ready,a)<std::tie(y.cell,y.ready,b);
        });
        for (auto id:ready) {
            auto& v=trips[id];
            if (!remaining[v.cell]) continue;
            --remaining[v.cell];
            v.waited+=now-v.ready;
            if (cells[v.cell].terminal) {
                served.push_back({id,v.cell,v.start,now,v.waited});
                v={};
            } else {
                v.stage=VisitStage::moving;
                v.to=best[v.cell].next;
                v.entered=now;
                v.due=now+link_cost(cells[v.cell],cells[v.to]);
            }
        }
        std::sort(served.begin(),served.end(),[](const auto& a,const auto& b){return a.id<b.id;});
        ++now;
        return served;
    }
    void verify(const AccessFlow& f) const {
        CHECK(now==f.now() && counts()==f.counts() && next()==f.next_action());
        CHECK(std::ranges::equal(best,f.field().labels()) && std::ranges::equal(quota,f.quota()));
        std::vector<U32> lengths(grid.size());
        for (U32 i=0;i<trips.size();++i) {
            const auto* current=f.find(i);
            if (trips[i].id==UINT32_MAX) CHECK(!current);
            else {
                CHECK(current && *current==trips[i]);
                if (current->stage==VisitStage::queued) ++lengths[current->cell];
            }
        }
        for (U32 i=0;i<grid.size();++i) CHECK(lengths[i]==f.queue_size(i));
    }
};
void reference(Lattice grid,bool staged) {
    std::mt19937 rng(313);
    auto random=[&](U32 n){return static_cast<U32>(rng()%n);};
    const auto n=grid.size();
    Cells cells(n);
    cells[n/2].terminal=true;
    constexpr U32 slots=1025;
    AccessFlow f(grid,cells,Quotas(n,1),slots);
    Reference ref{grid,cells,Quotas(n,1),oracle(grid,cells),std::vector<Visit>(slots)};
    auto work=f.fork_field();
    U32 completions=0;
    for (U32 tick=0;tick<1250;++tick) {
        if (tick%3==0) {
            std::vector<FlowEdit> edits;
            for (U32 k=0;k<4;++k) {
                const auto i=random(n);
                if (std::any_of(edits.begin(),edits.end(),[&](auto e){return e.travel.index==i;}))
                    continue;
                const TravelCell after{random(9)?1+random(random(8)?5:63):0u,!random(12)};
                const U32 cap=random(5);
                edits.push_back({{i,ref.cells[i],after},ref.quota[i],cap});
                ref.cells[i]=after;
                ref.quota[i]=cap;
            }
            ref.best=oracle(grid,ref.cells);
            if (staged) CHECK(work.prepare(edits) && f.publish(work));
            else CHECK(f.apply(edits));
        }
        for (U32 i=0;i<13;++i) {
            const U32 id=random(slots),start=random(n);
            const bool vacant=ref.trips[id].id==UINT32_MAX;
            CHECK(f.submit(id,start)==vacant);
            if (vacant) ref.trips[id]={id,start,no_cell,VisitStage::pending,tick,tick,0,0,0};
        }
        if (tick%37==0) {
            CHECK(f.restore(f.snapshot()));
            if (staged) work=f.fork_field();
        }
        ref.verify(f);
        const auto expected=ref.step();
        CHECK(std::ranges::equal(f.step(),expected));
        completions+=static_cast<U32>(expected.size());
        ref.verify(f);
    }
    CHECK(completions>500);
}

void publication() {
    const auto grid=Lattice::rectangle(6,1);
    Cells street(6);
    street[0].terminal=true;
    AccessFlow f(grid,street,Quotas(6,1),12);
    AccessFlow other(grid,street,Quotas(6,1),12);
    const std::array block{FlowEdit{{2,{1,false},{0,false}},1,1}};
    const std::array unblock{FlowEdit{{2,{0,false},{1,false}},1,1}};
    const std::array stop{FlowEdit{{3,{1,false},{1,false}},1,0}};
    const std::array allow{FlowEdit{{3,{1,false},{1,false}},0,2}};
    auto peer=f.fork_field();
    auto work=f.fork_field();
    const auto cold=work.storage_bytes();
    CHECK(cold && !work.prepared() && !f.publish(work));
    work.warm();
    CHECK(work.storage_bytes()>cold && !work.prepared());
    CHECK(!work.prepare(unblock));
    CHECK(peer.prepare(stop));
    CHECK(f.submit(5,4) && f.submit(0,3));
    // A worker owns only the detached field. The owner can continue moving
    // people and grow the slot map, even across the planned publication.
    auto ready=std::async(std::launch::async,[&]{return work.prepare(block);});
    CHECK(f.step().empty());
    f.grow(50);
    CHECK(f.submit(49,3));
    CHECK(ready.get() && work.prepared() && !work.prepare(stop));
    CHECK(!other.publish(work) && work.prepared());
    auto bad=f.snapshot(); bad.slots=0;
    CHECK(!f.restore(std::move(bad)) && !f.apply(unblock));
    AccessFlow moved=std::move(f);
    auto plan=std::move(work);
    CHECK(!moved.publish(work) && !work.prepared() && !work.storage_bytes());
    CHECK(moved.publish(plan) && !plan.prepared() && !moved.publish(plan));
    CHECK(!moved.publish(peer) && peer.prepared());
    CHECK(moved.step().empty() && moved.counts()==AccessTraffic{0,3,0,3});
    CHECK(moved.find(0)->cell==2 && moved.find(49)->cell==3 && moved.find(5)->cell==3);
    CHECK(plan.prepare(stop) && moved.publish(plan));
    CHECK(plan.prepare(unblock) && moved.publish(plan));
    CHECK(moved.counts().stalled==2 && moved.step().empty());
    CHECK(plan.prepare(allow) && moved.publish(plan));
    CHECK(!moved.counts().stalled && moved.step().empty());
    CHECK(moved.find(49)->due==4 && moved.find(5)->due==4);
    // Competing edit and inverse restore the same value but not the same
    // revision. A restore of exactly the same bytes is also a new world.
    CHECK(plan.prepare(block));
    CHECK(moved.apply(block) && moved.apply(unblock) && !moved.publish(plan));
    const auto before=moved.snapshot();
    auto stale=moved.fork_field();
    CHECK(stale.prepare(block) && moved.restore(before) && !moved.publish(stale));
    CHECK(moved.snapshot().visits==before.visits && moved.snapshot().cells==before.cells);
    auto late=[&]{
        AccessFlow temp(grid,street,Quotas(6,1),12);
        return temp.fork_field();
    }();
    CHECK(late.prepare(block) && !other.publish(late));
    auto idle=moved.fork_field();
    CHECK(idle.prepare({}) && moved.publish(idle) && moved.field().affected().empty());
    CHECK(idle.prepare(block) && moved.publish(idle));
    CHECK(moved.step().front().id==0 && moved.counts().stalled==2);
}

void validation() {
    auto grid=Lattice::rectangle(2,2);
    AccessFlow f(grid,{{1,false},{2,true},{2,false},{4,false}},{1,1,1,1},8);
    CHECK(f.submit(1,0) && f.submit(2,0) && f.step().empty() && f.submit(0,2));
    auto original=f.snapshot();
    CHECK(original.visits.size()==3 && original.visits[2].stage==VisitStage::queued);
    auto same=[&] {
        auto now=f.snapshot();
        CHECK(now.visits==original.visits && now.cells==original.cells &&
              now.quota==original.quota && now.now==original.now);
    };
    auto reject=[&](auto mutate) {
        auto bad=original;
        mutate(bad);
        CHECK(!f.restore(std::move(bad)));
        same();
    };
    reject([](auto& s){s.slots++;});
    reject([](auto& s){s.now=UINT64_MAX;});
    reject([](auto& s){s.grid=Lattice::rectangle(4,1);});
    reject([](auto& s){s.cells.pop_back();});
    reject([](auto& s){s.quota.clear();});
    reject([](auto& s){s.visits[2].id=s.visits[1].id;});
    reject([](auto& s){s.visits[0].start=0;});
    reject([](auto& s){s.visits[1].to=3;});
    reject([](auto& s){s.visits[1].due=UINT64_MAX;});
    reject([](auto& s){s.visits[1].entered=s.now;});
    reject([](auto& s){s.visits[1].waited=99;});
    reject([](auto& s){s.visits[2].stage=static_cast<VisitStage>(42);});
    reject([](auto& s){s.visits[2].ready=s.now;});
    const FlowEdit a{{0,{1,false},{2,false}},1,2};
    CHECK(!f.apply(std::array{a,a}));
    CHECK(!f.apply(std::array{a,FlowEdit{{1,{2,true},{1,false}},0,3}}));
    CHECK(!f.apply(std::array{a,FlowEdit{{2,{4,true},{1,true}},1,1}}));
    CHECK(!f.apply(std::array{FlowEdit{{no_cell,{},{1,false}},0,1}}));
    same();
}
}
int main() {
    basics();
    deadlines();
    validation();
    publication();
    for (bool staged:{false,true}) {
        reference(Lattice::rectangle(10,7),staged);
        reference(Lattice::globe(2),staged);
    }
}
