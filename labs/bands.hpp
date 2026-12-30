#pragma once
#include "population.hpp"
#include "crossing.hpp"
#include <memory>
#include <vector>

// A stable prefix of each place's original resident slots works locally.
// Immigrants before and after the prefix remain eligible for migration.
// Use prefix differences so the sum rounds only once over all districts.
namespace lab {
struct DistrictBands {
    U32 rows,places,large,share;
    U32 stagger=0; // Maximum shift offset to either side of local solar time.
    using Offsets=std::shared_ptr<const std::vector<U32>>;
    Offsets offsets{};
    bool valid_offsets() const {
        if (!offsets) return true;
        if (large>=places || offsets->size()!=U64{places}+1 || offsets->back()!=rows ||
            offsets->front()!=0) return false;
        for (U32 i=0;i<places;++i) {
            const auto n=(*offsets)[i+1];
            if (n<=(*offsets)[i] || (i<large && n!=U64{i+1}*Crossing::roster)) return false;
        }
        return true;
    }
    U32 first(U32 district) const noexcept {
        if (offsets) return (*offsets)[district];
        const U32 base=large*Crossing::roster;
        if (district<large) return district*Crossing::roster;
        return base+static_cast<U32>((U64{district-large}*(rows-base)+
            places-large-1)/(places-large));
    }
    Range workers(U32 district) const noexcept {
        const auto lo=first(district),hi=first(district+1);
        const U32 count=district<large?Crossing::requests:
            static_cast<U32>(U64{hi}*share/100-U64{lo}*share/100);
        return {lo,lo+count};
    }
};
} // namespace lab
