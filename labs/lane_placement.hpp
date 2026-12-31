#pragma once
#include "worker_placement.hpp"
#include <optional>
#include <utility>

// Windows experiment for hybrid processors. This is a host policy, not
// part of the runtime plan, the archive or the logical input stream.
namespace lab::bench {
inline meridian::Executor::WorkerSetup place_lanes(unsigned lanes,unsigned town_lanes,
                                                   std::optional<OnCores>& owner,bool by_class) {
    const auto shape=Placement::choose(1);
    const auto primary=shape.physical;
    const auto town=shape.permitted&~primary;
    const auto low_power=shape.drawing;
    require(town_lanes && town_lanes<lanes &&
            lanes-town_lanes==static_cast<unsigned>(std::popcount(primary)) &&
            town_lanes<=static_cast<unsigned>(std::popcount(town)),
            "lane placement needs one primary lane per performance core and enough remaining processors");

    std::vector<DWORD_PTR> masks;
    masks.reserve(lanes);
    const auto take=[&](DWORD_PTR available) {
        while (available && masks.size()<lanes) {
            masks.push_back(DWORD_PTR{1}<<std::countr_zero(available));
            available&=available-1;
        }
    };
    // Give the primary group one hardware thread per performance core.
    // Use the efficient cores before assigning any remaining siblings.
    take(primary);
    take(low_power);
    take(town&~low_power);
    require(masks.size()==lanes,"insufficient lane masks");
    // Keep the same lane order and concurrency when assigning whole
    // classes. Windows may move a worker between cores of the same class.
    if (by_class) {
        for (auto& target:masks) {
            if (target&primary) target=primary;
            else if (target&low_power) target=low_power;
            else target=town&~low_power;
        }
    }
    owner.emplace(masks.front());
    std::cout<<"layout="<<(by_class?"classes":"lanes")<<" primary_mask="<<primary<<" town_mask="<<town
             <<" efficient_mask="<<low_power<<" owner_mask="<<masks.front()<<" lane_masks=";
    for (unsigned i=0;i<lanes;++i) std::cout<<(i?",":"")<<masks[i];
    std::cout<<std::endl;
    return [pins=std::move(masks)](std::uint32_t i) {
        require(SetThreadAffinityMask(GetCurrentThread(),pins.at(i))!=0,"cannot bind runtime lane");
    };
}
} // namespace lab::bench
