#pragma once

#include "crossing.hpp"
#include "population.hpp"
#include "pulse.hpp"
#include <meridian/periodic_meters.hpp>

namespace lab {
struct WorkCycles {
    static constexpr U32 stride=Crossing::roster/4,team=Crossing::requests/4;
    U32 count,cities,layout;
    bool operator==(const WorkCycles&) const=default;
    std::optional<MeterCycle> operator()(U32 i) const noexcept {
        if (i<cities*stride && i%stride<team) return std::nullopt;
        const pulse::Pulse p{i,count,Population::period,layout-1};
        return MeterCycle{p.first,p.speed,p.unused};
    }
};

// Team membership, time scale and phase layout belong to this lab only.
class WorkClock : public PeriodicMeters<Population::period,WorkCycles> {
public:
    bool activate(U32 layout,U32 cities) {
        if (!cities || cities>16 || cities*WorkCycles::stride>size() || (layout!=1 && layout!=2)) return false;
        return PeriodicMeters::activate({size(),cities,layout});
    }
};
} // namespace lab
