#include "check.hpp"
#include <meridian/periodic_meters.hpp>
#include <array>
#include <iostream>

namespace {
using namespace meridian;
struct Cycles {
    bool operator==(const Cycles&) const=default;
    std::optional<MeterCycle> operator()(MeterId i) const noexcept {
        if (i%3==1) return std::nullopt;
        return MeterCycle{1+i%7,5,2};
    }
};

void compare() {
    std::vector<Meter> rows;
    for (MeterId i=0;i!=130;++i) {
        if (const auto p=Cycles{}(i)) rows.push_back({5*(7-p->first),33,5});
        else rows.push_back({20,3,-5});
    }
    PeriodicMeters<7,Cycles> fast;
    fast.install(Meters(rows));
    Meters dense(rows);
    CHECK(fast.activate(Cycles{}));
    // Force a fixed row to change rate during the second cycle. The whole
    // table materializes and all subsequent restarts must become explicit.
    for (Tick t=1;t<=35;++t) {
        const auto ref=dense.advance(t);
        std::vector<MeterHit> actual;
        fast.visit_due(t,[&](MeterHit h,bool fixed) {
            CHECK(fixed==(t<=10 && h.id%3!=1));
            actual.push_back(h);
        });
        CHECK(std::ranges::equal(ref,actual));
        std::vector<MeterEdit> reset;
        for (const auto& h:ref) if (h.rate==5) reset.push_back({h.id,{33,33,0},{0,33,5}});
        CHECK(dense.apply(reset));
        if (t>10) CHECK(fast.apply(reset));
        if (t==10) {
            auto before=fast.at(2);
            MeterEdit change{2,before,{before.value,55,3}};
            CHECK(fast.apply({&change,1}) && dense.apply({&change,1}));
            CHECK(!fast.recurring() && fast.interrupted_rules()==1);
        }
        CHECK(fast.freeze().snapshot()==dense.snapshot());
        for (MeterId i=0;i<rows.size();++i) {
            CHECK(fast.at(i)==dense.at(i));
            CHECK(fast.due(i)==dense.due(i));
        }
    }
}
void limits() {
    PeriodicMeters<7,Cycles> fast;
    std::array<Meter,1> row{{{30,33,5}}};
    fast.install(Meters(row));
    CHECK(fast.activate(Cycles{}));
    const auto frozen=fast.freeze();
    auto unexpected=[](MeterHit,bool){CHECK(false);};
    THROWS_AS(std::out_of_range,fast.visit_due(2,unexpected));
    THROWS_AS(std::out_of_range,fast.visit_due(0,unexpected));
    CHECK(fast.now()==0);
    std::uint32_t count=0;
    fast.visit_due(1,[&](MeterHit hit,bool fixed) {
        CHECK(hit.id==0 && hit.unused==2 && hit.rate==5 && hit.target==33 && fixed);
        ++count;
    });
    CHECK(count==1 && fast.at(0)==Meter{0,33,5} && frozen.snapshot().rows[0]==row[0]);
    fast.install(Meters(row,UINT64_MAX-8)); // divisible by 7
    CHECK(fast.activate(Cycles{}));
    fast.visit_due(UINT64_MAX-7,[&](MeterHit hit,bool fixed){CHECK(fixed && hit.id==0);});
    THROWS_AS(std::out_of_range,fast.visit_due(UINT64_MAX-6,unexpected));
    CHECK(fast.now()==UINT64_MAX-7);
}
}
int main() {
    compare();
    limits();
    std::cout<<"periodic_visitor=PASS\n";
}
