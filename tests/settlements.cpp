#include "check.hpp"
#include <sstream>
#include "../labs/settlements.hpp"
#include "../labs/basins.hpp"

using namespace lab;
using namespace lab::daily;
namespace {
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
    const auto mid=phase+close_at+2;
    std::optional<Settlements::Frozen> saved;
    std::string original;
    for (U32 i=0;i<Population::period;++i) {
        world.step(pool);
        copy->step(pool);
        CHECK(world.totals()==copy->totals() && std::ranges::equal(world.loads(),copy->loads()));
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
