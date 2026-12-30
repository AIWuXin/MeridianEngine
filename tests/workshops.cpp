#include "check.hpp"
#include "../labs/scenario.hpp"
#include <sstream>

namespace {
using namespace lab;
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
    Executor one(1),pool(4);
    for (auto layout:{1u,2u}) {
        auto test=std::make_unique<Scenario>();
        test->initialize(200'000,2,2,one,true,0,layout);
        check_team(*test,0);
        auto first=test->snapshot();
        CHECK(first.workshops && first.header.schema==Scenario::schema+1+Scenario::with_jobs);
        auto other=restore(bytes(first,ArchivePacking::compact));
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
            CHECK(bytes(candidate->snapshot())==expected);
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
                invalid.workshops->state=Meters(values.rows,values.now).freeze();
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
