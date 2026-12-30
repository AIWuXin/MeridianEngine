#include "check.hpp"
#include <sstream>
#include "../labs/settlements.hpp"
#include "../labs/basins.hpp"
#include "../labs/ss_clock.hpp"
#include "../labs/locality.hpp"

using namespace lab;
using namespace lab::daily;
namespace {
void time_budget() {
    bench::Budget target;
    for (const double t:{.5,1.,.75,.25,.25,.25}) target.add(t);
    CHECK(target.steps==6 && target.over==2 && target.late==4 && !target.backlog);
    CHECK(target.peak==750'000 && target.peak_tick==2 && target.recovered==5);
    CHECK(target.recovery==750'000 && target.total==3'000'000);
    target.add(1.5);
    CHECK(target.peak==1'000'000 && target.recovered==bench::Budget::missing && !target.recovery);
}
void locality() {
    ArrayCache<1,2> lines;
    // Three lines compete for one two-way set. The second reference to
    // line zero keeps it resident through the first eviction.
    for (auto line:{0,8,0,16,0,8}) lines.access(line);
    CHECK(lines.references()==6 && lines.misses()==4);
    const DistrictBands layout{600'000,600,0,40,solar_spread};
    Settlements trial(layout),serial(layout);
    trial.align_results(true);
    trial.wake_wheel(true);
    Executor pool(4),one(1);
    TownProfile profile;
    // Include a non-multiple tail and change the alignment at a barrier.
    for (U32 i=0;i<500;++i) {
        trial.grain(i<300?8u:13u);
        trial.step(pool,nullptr,false,i<300?&profile:nullptr);
        serial.step(one);
        CHECK(trial.totals()==serial.totals() && trial.active()==serial.active());
        if (i==400) trial.align_results(false);
    }
    CHECK(profile.boundaries && !profile.shared_line);
}

void bounded_wakes() {
    // Only one simultaneous reservation per id, for [now,now+half].
    // Validate the entire renewal before the first future write.
    WakeWheel clock(0,8);
    CHECK(clock.size()==0 && clock.due().empty());
    CHECK(!clock.push(0,half+1) && !clock.push(8,0));
    CHECK(clock.push(5,0) && clock.push(2,0) && clock.push(1,half));
    CHECK(!clock.push(2,0) && !clock.push(5,half));
    CHECK(clock.size()==3 && clock.now()==0);
    CHECK(std::ranges::equal(clock.due(),std::array{2u,5u}));
    std::array<Work,2> pair{};
    pair[0].next=1;
    pair[1].next=half+1;
    CHECK(!clock.renew(pair));
    CHECK(!clock.renew(std::span{pair}.first(1)));
    pair[1].next=0;
    CHECK(!clock.renew(pair));
    CHECK(clock.now()==0 && clock.size()==3);
    CHECK(std::ranges::equal(clock.due(),std::array{2u,5u}));
    pair[1].next=half;
    CHECK(clock.renew(pair) && clock.now()==1 && !clock.push(7,0));
    CHECK(std::ranges::equal(clock.due(),std::array{2u}));
    pair[0].next=half;
    CHECK(clock.renew(std::span{pair}.first(1)));
    while (clock.now()<half) CHECK(clock.due().empty() && clock.renew({}));
    CHECK(std::ranges::equal(clock.due(),std::array{1u,2u,5u}));
    std::array<Work,3> next{};
    for (U32 i=0;i<3*half;++i) {
        const Tick t=clock.now();
        for (auto& w:next) w.next=t+1;
        CHECK(clock.renew(next) && clock.now()==t+1 && clock.size()==3);
        CHECK(std::ranges::equal(clock.due(),std::array{1u,2u,5u}));
    }
    WakeWheel tail(UINT64_MAX-1,1);
    CHECK(!tail.push(0,UINT64_MAX) && tail.push(0,UINT64_MAX-1));
    pair[0].next=0;
    CHECK(!tail.renew(std::span{pair}.first(1)) && tail.now()==UINT64_MAX-1);
}

// Dense Transit retains idle graphs. A sleeping town materializes the same
// graph at its next action. Compare at the current *logical* time, including
// an empty interval that spans a bridge opening.
void exact_steps(U32 lanes,bool compact,bool wheel=false,bool reuse=false,bool pair=false,
                 PlanMethod method=PlanMethod::compute) {
    DistrictBands layout{8'000,8,0,40,solar_spread};
    Executor serial(1),workers(lanes);
    Settlements dense(layout,true),test(layout,false,compact);
    test.wake_wheel(wheel);
    test.reuse_networks(reuse);
    test.two_queues(pair);
    test.plan_method(method);
    test.grain(lanes==4?4u:24u);
    std::vector<proof::Wake> expected,actual;
    std::vector<Journey> a,b;
    U64 admissions=0,arrivals=0,submissions=0;
    TownProfile profile;
    for (Tick tick=0;tick<Population::period+half;++tick) {
        dense.step(serial,&expected);
        test.step(workers,&actual,false,reuse?&profile:nullptr);
        CHECK(dense.now()==tick+1 && test.now()==dense.now());
        CHECK(test.totals()==dense.totals() && test.active()==dense.active());
        CHECK(std::ranges::equal(dense.loads(),test.loads()));
        std::size_t k=0;
        for (U32 i=0;i<layout.places;++i) {
            const auto& left=dense.towns()[i];
            const auto& right=test.towns()[i];
            const auto& at=left.place;
            auto verify=[&](bool ok,const char* field,U64 id,U64 before,U64 after) {
                if (!ok) {
                    std::cerr<<"seed="<<Population::seed<<" lanes="<<lanes<<" tick="<<tick
                             <<" phase=town object="<<i<<" field="<<field<<" id="<<id
                             <<" expected="<<before<<" actual="<<after
                             <<" wave_start="<<at.begins(at.ordinal(tick))<<'\n';
                    throw std::runtime_error("settlement replay mismatch");
                }
            };
            CHECK(expected[i].place==i);
            const proof::TrafficLog empty;
            const auto& ref=expected[i];
            const auto& log=k<actual.size() && actual[k].place==i?
                static_cast<const proof::TrafficLog&>(actual[k++]):empty;
            verify(ref==log,"traffic",0,ref.admissions.size(),log.admissions.size());
            const auto& x=dense.records(i);
            const auto& y=test.records(i);
            verify(x.size()==y.size(),"record_count",0,x.size(),y.size());
            if (x!=y) {
                const auto p=std::mismatch(x.begin(),x.end(),y.begin(),y.end());
                verify(false,"record",p.first-x.begin(),*p.first,*p.second);
            }
            submissions+=ref.requests.size();
            arrivals+=ref.arrivals.size();
            admissions+=ref.admissions.size();
            // Trip-id order is the API's event order. Capacity disappears
            // at the end of the tick, so reconstruct it at admission time.
            const auto start=at.begins(at.ordinal(tick));
            const bool closed=tick>=start+close_at && tick<start+reopen_at;
            std::array<U32,edge_count> used{};
            for (const auto& e:log.admissions) {
                const auto p=at.road(e.link,closed);
                CHECK(e.entered==tick && e.due==tick+p.ticks && e.units==1);
                CHECK(++used.at(e.link)<=p.capacity);
                if (e.link<2 && at.gated()) CHECK(tick%10==2*e.link || tick%10==2*e.link+4);
            }
            left.flow->copy_journeys(a);
            b.clear();
            if (right.flow) right.flow->copy_journeys(b);
            verify(a==b,"journey",0,a.size(),b.size());
            CHECK(b.size()==test.loads()[i].total());
            if (right.flow) {
                auto l=left.flow->snapshot(),r=right.flow->snapshot();
                CHECK(l.now==test.now() && r.now<=l.now && right.flow->next_action()>=l.now);
                CHECK(l.links==r.links && l.timetable==r.timetable &&
                      left.flow->next_action()==right.flow->next_action());
            } else CHECK(a.empty() && left.flow->snapshot().links==at.roads(closed));
        }
        CHECK(k==actual.size() && submissions==test.totals().sent && arrivals==test.totals().arrived);
        CHECK(submissions-arrivals==test.active().total());
    }
    CHECK(test.audit()==dense.audit() && admissions && arrivals);
    if (method==PlanMethod::attributes) CHECK(test.choice_bytes()>=test.agents());
    test.plan_method(PlanMethod::compute);
    CHECK(!test.choice_bytes());
    if (reuse) {
        CHECK(profile.reused && profile.parked && profile.reused<=profile.parked);
        CHECK(test.cached_payload()<=FlowCache::max_payload*FlowCache::blocks*FlowCache::slots);
        test.reuse_networks(false);
        CHECK(test.cached_payload()==0);
    }
    std::cout<<"lanes="<<lanes<<" compact="<<compact<<" wheel="<<wheel
             <<" reused="<<profile.reused<<" pair="<<pair<<" plan="<<static_cast<int>(method)<<" ticks="<<test.now()
             <<" admissions="<<admissions<<" arrivals="<<arrivals<<" differences=0\n";
}

void compare(U32 share,bool skew=false) {
    DistrictBands layout{48'000,48,0,share};
    if (skew) {
        std::vector<U32> edges{0};
        for (U32 i=0;i<layout.places/3;++i) {
            edges.push_back(edges.back()+100);
            edges.push_back(edges.back()+400);
            edges.push_back(edges.back()+2500);
        }
        layout.offsets=std::make_shared<const std::vector<U32>>(std::move(edges));
    }
    Executor serial(1),pool(4);
    Settlements dense(layout,true),scheduled(layout);
    CHECK(dense.fingerprint()==scheduled.fingerprint() && dense.weighted()==skew);
    std::vector<Journey> a,b;
    for (U32 t=0;t<2*Population::period;++t) {
        dense.step(serial);
        scheduled.step(pool);
        CHECK(dense.totals()==scheduled.totals());
        CHECK(dense.active()==scheduled.active());
        CHECK(std::ranges::equal(dense.loads(),scheduled.loads()));
        for (U32 i=0;i<layout.places;++i) {
            const auto& one=dense.towns()[i];
            const auto& other=scheduled.towns()[i];
            if (other.flow) {
                one.flow->copy_journeys(a);
                other.flow->copy_journeys(b);
                CHECK(a==b);
            }
            if (t%997==0 || t+1==2*Population::period) CHECK(dense.records(i)==scheduled.records(i));
        }
    }
    CHECK(dense.audit()==scheduled.audit());
    CHECK(dense.visited()==U64{layout.places}*dense.now() && scheduled.visited()*5<dense.visited());
    CHECK(scheduled.finish_open_waves()==dense.finish_open_waves());
    CHECK(scheduled.finish_open_waves().arrived==4*scheduled.agents());
    if (share>10) CHECK(scheduled.totals().changes>0);
}

std::string encode(const Settlements::Frozen& sample) {
    std::ostringstream file(std::ios::binary);
    ArchiveWriter w(file,{4,52,sample.tick},ArchivePacking::compact);
    sample.write(w,1);
    w.finish();
    return file.str();
}
std::unique_ptr<Settlements> decode(const std::string& data,DistrictBands layout) {
    std::istringstream file(data,std::ios::binary);
    ArchiveReader r(file);
    auto next=Settlements::read(r,1,layout);
    r.finish();
    return next;
}
void saving() {
    const DistrictBands layout{32'000,32,0,40,solar_spread};
    Settlements world(layout);
    Executor pool(3);
    const auto phase=world.towns()[0].place.phase;
    auto resume=[&] {
        const auto bytes=encode(world.freeze());
        auto restored=decode(bytes,layout);
        CHECK(encode(restored->freeze())==bytes);
        return restored;
    };
    auto copy=resume();
    world.wake_wheel(true);
    world.reuse_networks(true);
    world.two_queues(true);
    world.plan_method(PlanMethod::attributes);
    const auto mid=phase+close_at+2;
    std::optional<Settlements::Frozen> saved;
    std::string original;
    for (U32 i=0;i<Population::period;++i) {
        world.step(pool);
        copy->step(pool);
        CHECK(world.totals()==copy->totals() && std::ranges::equal(world.loads(),copy->loads()));
        if (i==mid+20) world.wake_wheel(false);
        if (i==mid) world.plan_method(PlanMethod::departures);
        if (i==mid+12) world.plan_method(PlanMethod::compute);
        if (i==mid+23) world.plan_method(PlanMethod::attributes);
        if (i==mid+61) world.wake_wheel(true);
        if (i==mid) {
            saved=world.freeze();
            CHECK(saved->totals.sent>saved->totals.arrived && !saved->slices[0].words.empty());
            original=encode(*saved);
            auto bad=*saved;
            bad.slices[0].words.front()=UINT32_MAX;
            THROWS_AS(std::runtime_error,decode(encode(bad),layout));
            bad=*saved;
            bad.records.edit(0).assign(layout.workers(0).size(),UINT64_MAX);
            THROWS_AS(std::runtime_error,decode(encode(bad),layout));
            THROWS_AS(std::runtime_error,decode(original,{32'000,32,0,39}));
        }
        if (i==phase || i+1==phase+close_at || i==mid || i==phase+reopen_at ||
            i+1==half || i==mid+half || i+1==Population::period) {
            CHECK(encode(world.freeze())==encode(copy->freeze()));
            copy=resume();
            copy->wake_wheel(i>=half);
            copy->reuse_networks(i>=mid);
            copy->two_queues(i>=mid);
            copy->plan_method(i>=mid?PlanMethod::departures:PlanMethod::attributes);
        }
    }
    CHECK(world.audit()==copy->audit() && encode(*saved)==original);
}

void midnight() {
    // Many different starting longitudes, including a wave in progress
    // on the global day boundary. Its departure clock must not roll over.
    const DistrictBands layout{600'000,600,0,10,half};
    Settlements a(layout);
    Executor workers(2);
    while (a.now()!=Population::period) a.step(workers);
    CHECK(a.active().total() && a.totals().sent<2*a.agents());
    Settlements::Frozen split;
    const auto n=a.prepare(split);
    CHECK(n>1);
    workers.run(n,1,[&](U32 i,Range){a.capture(split,n-i-1);});
    CHECK(encode(split)==encode(a.freeze()));
    auto b=decode(encode(split),layout);
    b->wake_wheel(true);
    b->plan_method(PlanMethod::departures);
    CHECK(a.audit()==b->audit() && a.finish_open_waves()==b->finish_open_waves());
    for (U32 i=0;i<limit;++i) {
        a.step(workers);
        b->step(workers);
        CHECK(a.active()==b->active() && a.totals()==b->totals());
    }
    CHECK(encode(a.freeze())==encode(b->freeze()));
}
void basins() {
    const DistrictBands uniform{30'000'000,30'000,4,40,solar_spread};
    const auto layout=basin_bands(uniform);
    CHECK(layout.valid_offsets());
    CHECK(*layout.offsets==*basin_bands(uniform).offsets);
    CHECK(uniform.first(1000)!=layout.first(1000));
    U32 workers=0,at_floor=0,at_cap=0;
    for (U32 i=0;i<layout.places;++i) {
        const auto range=layout.workers(i);
        const auto count=layout.first(i+1)-layout.first(i);
        CHECK(range.begin==layout.first(i) && range.end<=layout.first(i+1));
        workers+=range.size();
        if (i<layout.large) {
            CHECK(count==100'000 && range.size()==40'000);
        } else {
            CHECK(count>=100 && count<=2500 && range.size()>=40 && range.size()<=1000);
            at_floor+=count==100;
            at_cap+=count==2500;
        }
    }
    CHECK(workers==12'000'000 && at_floor && at_cap && layout.first(layout.places)==layout.rows);
    DistrictBands small{1'200'000,1200,4,40,solar_spread};
    const auto grouped=basin_bands(small);
    Settlements trial(grouped);
    Executor pool(2);
    for (U32 i=0;i<181;++i) trial.step(pool);
    const auto sample=encode(trial.freeze());
    auto resumed=decode(sample,grouped);
    resumed->reuse_networks(true);
    resumed->two_queues(true);
    resumed->plan_method(PlanMethod::departures);
    CHECK(resumed->weighted() && resumed->agents()==320'000);
    CHECK(resumed->active().total() && encode(resumed->freeze())==sample);
    while (trial.now()<half) {
        trial.step(pool);
        resumed->step(pool);
        CHECK(resumed->active()==trial.active() && resumed->totals()==trial.totals());
    }
    CHECK(resumed->audit()==trial.audit());
    CHECK(encode(resumed->freeze())==encode(trial.freeze()));
    THROWS_AS(std::runtime_error,decode(sample,small));
    auto test=small;
    auto check_bad=[&](std::vector<U32> edges){
        test.offsets=std::make_shared<const std::vector<U32>>(std::move(edges));
        CHECK(!test.valid_offsets());
        THROWS_AS(std::runtime_error,Settlements{test});
    };
    check_bad({});
    auto edges=*grouped.offsets;
    edges.back()--;
    check_bad(edges);
    edges.back()++;
    edges[1]++;
    check_bad(edges);
    edges[1]--;
    edges[25]=edges[24];
    check_bad(edges);
}
void population() {
    const DistrictBands b{30'000'000,30'000,4,40};
    U32 active=0;
    for (U32 i=0;i<b.places;++i) {
        const auto r=b.workers(i);
        active+=r.size();
        CHECK(r.begin==b.first(i) && r.end<=b.first(i+1));
        if (i>=b.large) {
            CHECK(r.size()==394 || r.size()==395);
            CHECK((U64{r.begin-400'000}*29'996)/29'600'000+4==i);
        } else CHECK(r.size()==40'000 && r.begin==i*100'000);
    }
    CHECK(active==12'000'000 && b.first(b.places)==b.rows);
}
}
int main() try {
    time_budget();
    locality();
    bounded_wakes();
    exact_steps(1,false);
    exact_steps(4,true);
    exact_steps(8,true,true);
    exact_steps(4,true,true,true);
    exact_steps(1,true,false,false,true);
    exact_steps(8,true,true,true,true);
    exact_steps(4,true,true,false,true,PlanMethod::attributes);
    exact_steps(8,true,true,true,true,PlanMethod::departures);
    exact_steps(4,false,true);
    population();
    basins();
    saving();
    midnight();
    compare(4);
    compare(40);
    compare(100);
    compare(40,true);
} catch (const std::exception& error) {
    std::fprintf(stderr,"%s\n",error.what());
    return 1;
}
