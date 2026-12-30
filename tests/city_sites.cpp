#include "check.hpp"
#include "../labs/city_sites.hpp"
#include <cstdio>

int main() {
    using namespace lab::city;
    auto initial=Generator{}.build();
    auto same=Generator{}.build();
    CHECK(initial.records==same.records && initial.digest==same.digest);
    CHECK(!initial.homes.empty() && !initial.wells.empty() && initial.landmarks.size()==4);
    const auto count=initial.records.size();
    SitePlan plan(source,std::move(initial.records),budget);
    const auto view=plan.view();
    CHECK(view.coverage().plots==count && view.coverage().cells==plan.grid().occupied());
    CHECK(plan.find(refuge));
    U32 wrong_bank=0,natural=0;
    for (auto& r:same.records) {
        const auto& p=r.plot;
        CHECK(plan.find(p.id) && *plan.find(p.id)==r);
        CHECK(type(r)<kinds && scale(r)>0 && scale(r)<2);
        if (p.id%127==0) {
            const auto x=p.x+static_cast<int>(p.width)-1,y=p.y+static_cast<int>(p.height)-1;
            CHECK(view.at(x,y)==r && view.at(p.x,p.y)==r);
        }
        if (p.id<street_start || road(type(r))) continue;
        ++natural;
        auto material=lab::terrain::sample(grid.anchor(lab::terrain::crossing_frame,
            lab::terrain::radius,{p.x,p.y},p.width,p.height));
        if (material<7) ++wrong_bank;
    }
    std::printf("plots=%zu cells=%u homes=%zu wells=%zu gates=%zu towers=%zu cities=%zu pages=%zu\n",
        count,static_cast<U32>(plan.grid().occupied()),initial.homes.size(),initial.wells.size(),
        initial.gates.size(),initial.towers.size(),initial.landmarks.size(),view.pages());
    std::printf("land_checks=%u misplaced=%u digest=%llu\n",natural,wrong_bank,
        static_cast<unsigned long long>(initial.digest));
    std::fflush(stdout);
    CHECK(wrong_bank==0);
}
