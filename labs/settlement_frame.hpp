#pragma once
#include "settlements.hpp"

namespace lab::daily {
// A bounded observation of one chosen village plus global activity counts.
// There is no reference to a mutable network, the camera or the village cache.
struct Spot {
    U32 district;
    Load people;
    bool operator==(const Spot&) const=default;
};
struct Observation {
    Tick tick{};
    U64 agents{};
    DistrictBands::Offsets offsets{};
    Load active{};
    Totals totals{};
    std::vector<Spot> busy;
    U32 suggested=UINT32_MAX;
    Address focus{};
    std::vector<Journey> trips;
    Records people;
    explicit operator bool() const noexcept { return agents!=0; }
    const Journey* find(U32 id) const {
        auto it=std::lower_bound(trips.begin(),trips.end(),id,
            [](const Journey& j,U32 key) {return j.request.id<key;});
        return it!=trips.end() && it->request.id==id?&*it:nullptr;
    }
    void update(const Settlements& source,U32 district) {
        tick=source.now();
        agents=source.agents();
        offsets=source.bands().offsets;
        totals=source.totals();
        active=source.active();
        busy.clear();
        suggested=UINT32_MAX;
        auto loads=source.loads();
        U32 peak=0;
        for (U32 i=0;i<loads.size();++i) if (const auto load=loads[i].total()) {
            busy.push_back({i+source.first(),loads[i]});
            const auto score=load+loads[i].queued;
            if (score>peak) {
                peak=score;
                suggested=i+source.first();
            }
        }
        auto towns=source.towns();
        if (district<source.first() || district-source.first()>=towns.size())
            district=suggested==UINT32_MAX?source.first():suggested;
        const auto& town=towns[district-source.first()];
        focus=town.place;
        people=source.records(district-source.first());
        trips.clear();
        if (town.flow) town.flow->copy_journeys(trips);
        require(trips.size()==loads[district-source.first()].total(),"wrong village frame");
    }
};
} // namespace lab::daily
