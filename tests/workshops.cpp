#include "check.hpp"
#include "../labs/scenario.hpp"
#include <sstream>

namespace {
using namespace lab;
void interruption() {
    constexpr U32 count=25'037,period=Population::period;
    constexpr Tick base=Tick{95'999}*period;
    std::vector<Meter> original(count);
    for (U32 id=10'000;id<count;++id) {
        const pulse::Pulse p(id,count,period,0);
        original[id]={(period-p.first)*p.speed,p.top,static_cast<std::int64_t>(p.speed)};
    }
    WorkClock clock;
    clock.install(Meters(original,base));
    Meters reference(original,base);
    CHECK(clock.activate(1,1) && clock.active()==reference.active());
    const auto frozen=clock.freeze();
    THROWS_AS(std::out_of_range,clock.advance(base+2));
    CHECK(clock.now()==base);
    for (Tick t=base+1;t<=base+64;++t) {
        const auto hits=reference.advance(t);
        CHECK(std::ranges::equal(clock.advance(t),hits));
        std::vector<MeterEdit> restarts;
        for (const auto& h:hits) restarts.push_back({h.id,{h.target,h.target,0},{0,h.target,h.rate}});
        CHECK(reference.apply(restarts));
        if (t==base+32 || t==base+64) CHECK(clock.freeze().snapshot()==reference.snapshot());
    }
    constexpr U32 id=12'345;
    CHECK(clock.at(id)==reference.at(id) && clock.due(id)==reference.due(id));
    CHECK(!clock.apply(std::array{MeterEdit{id,{},{}}}) && clock.recurring());
    const auto before=reference.at(id);
    const std::array adjustments{MeterEdit{id,before,{before.value,before.value+5,2}},
                                 MeterEdit{id+1,reference.at(id+1),{}}};
    CHECK(clock.apply(adjustments) && !clock.recurring() && reference.apply(adjustments));
    CHECK(!clock.activate(1,1));
    for (Tick at=base+65;at<=base+71;++at) {
        CHECK(std::ranges::equal(clock.advance(at),reference.advance(at)));
        CHECK(clock.freeze().snapshot()==reference.snapshot());
    }
    CHECK(frozen.snapshot()==MeterState{base,original});
}
void unsorted() {
    std::vector<Crossing> cities;
    cities.emplace_back(42);
    cities.emplace_back(43);
    Workshops generic,fast;
    generic.initialize(1,50'000,2);
    fast.initialize(1,50'000,2);
    fast.methods(true,true);
    std::vector<Arrival> unordered{{7,0,0,0,0},{0,0,0,0,0},{4,0,0,0,0},{1,0,0,0,0}};
    auto ordered=unordered;
    std::sort(ordered.begin(),ordered.end(),[](auto a,auto b){return a.id<b.id;});
    for (U32 c=0;c<2;++c) {
        generic.receive(c,ordered);
        fast.receive(c,unordered);
    }
    proof::Production ref,got;
    generic.step(1,cities,nullptr,&ref);
    fast.step(1,cities,nullptr,&got);
    CHECK(fast.sorted_batches()==1 && !fast.ordered_batches());
    CHECK(got.joins==ref.joins && got.joins.size()==4 && got.hits==ref.hits);
    CHECK(generic.freeze().state.snapshot()==fast.freeze().state.snapshot());
    fast.methods(false,false);
    CHECK(generic.freeze().state.snapshot()==fast.freeze().state.snapshot());
}
std::string bytes(const Scenario::Frozen& state,ArchivePacking mode=ArchivePacking::raw) {
    std::ostringstream sink(std::ios::binary);
    ArchiveWriter out(sink,state.header,mode);
    state.save(out);
    out.finish();
    return sink.str();
}
std::unique_ptr<Scenario> restore(const std::string& data) {
    std::istringstream input(data,std::ios::binary);
    ArchiveReader in(input);
    return Scenario::load(in);
}
// Calculate the visible state from the four arrival records without
// consulting the meter index, including the first tick of the next day.
void check_team(const Scenario& trial,U32 watch) {
    const auto& city=trial.cities.front();
    const auto job=trial.workshops->describe(city,watch);
    const auto now=trial.calendar.now();
    const auto start=now?(now-1)/6000*6000:0;
    U32 mask=0,count=0;
    U64 work=0;
    for (U32 k=0;k<4;++k) {
        const auto at=city.local[watch/4*4+k].finish;
        if (at<start || at>=now) continue;
        mask|=1u<<k;
        work+=now-at-1;
        ++count;
    }
    CHECK(job && job.arrived==count && job.mask==mask && job.time==now && job.id==watch/4);
    CHECK(job.target==2141+draw(88,job.id,0,0)%400 && job.due==start+800);
    CHECK(job.value==std::min(work,job.target));
    if (work>=job.target)
        CHECK(count==4 && !job.forecast && job.finish==now-(work-job.target)/4);
    else if (count)
        CHECK(!job.finish && job.forecast==now+(job.target-work+count-1)/count);
    else CHECK(!job.forecast && !job.finish);
}
}

int main() {
    using namespace lab;
    interruption();
    unsorted();
    Executor one(1),pool(4);
    for (auto layout:{1u,2u}) {
        auto test=std::make_unique<Scenario>();
        test->initialize(200'000,2,2,one,true,0,layout);
        check_team(*test,0);
        auto first=test->snapshot();
        CHECK(first.workshops && first.header.schema==Scenario::schema+1+Scenario::with_jobs);
        auto other=restore(bytes(first,ArchivePacking::compact));
        other->workshops->methods(true,true);
        for (const U32 end:{110u,805u,6000u,6203u,12000u}) {
            while (test->calendar.now()<end) {
                test->step(one);
                other->step(pool);
                CHECK(test->workshops->signature()==other->workshops->signature());
                for (U32 watch:{0u,3642u,39999u}) {
                    check_team(*test,watch);
                    CHECK(test->workshops->describe(test->cities.front(),watch)==
                        other->workshops->describe(other->cities.front(),watch));
                }
            }
            auto image=other->snapshot(&pool);
            const auto expected=bytes(test->snapshot());
            CHECK(bytes(image)==expected);
            auto candidate=restore(bytes(image,ArchivePacking::compact));
            candidate->workshops->methods(true,true);
            CHECK(bytes(candidate->snapshot())==expected);
            if (end==805) CHECK(other->workshops->ordered_batches() && !other->workshops->sorted_batches());
            other=std::move(candidate);
            if (end==110) {
                // Valid CRCs cannot hide this splice: both meter clocks
                // and per-team progress must agree with traffic arrivals.
                auto foreign=image;
                foreign.workshops->state=first.workshops->state;
                THROWS_AS(std::runtime_error,restore(bytes(foreign)));
                auto invalid=image;
                ++invalid.workshops->counts[0];
                THROWS_AS(std::runtime_error,restore(bytes(invalid)));
                invalid=image;
                invalid.workshops->layout=layout==1?2u:1u;
                THROWS_AS(std::runtime_error,restore(bytes(invalid)));
                invalid=image;
                auto values=invalid.workshops->state.snapshot();
                values.rows[0]={89,89,0};
                WorkClock corrupted;
                corrupted.install(Meters(values.rows,values.now));
                invalid.workshops->state=corrupted.freeze();
                THROWS_AS(std::runtime_error,restore(bytes(invalid)));
            }
        }
        CHECK(test->audit(2)==other->audit(2));
        auto snap=test->snapshot();
        CHECK(snap.workshops->counts[0]==160'000 && snap.workshops->counts[1]==40'000);
        CHECK(snap.workshops->counts[2]>0 && snap.workshops->counts[2]<40'000);
        CHECK(snap.workshops->counts[3]==60'000);
        Scenario::release_pages(snap);
        CHECK(!snap.workshops);
        Scenario plain;
        plain.initialize(100'000,1,1,one);
        plain.capture(snap,&pool);
        CHECK(!snap.workshops && snap.header.schema==Scenario::schema+1);
        CHECK(!restore(bytes(snap))->workshops);
    }
}
