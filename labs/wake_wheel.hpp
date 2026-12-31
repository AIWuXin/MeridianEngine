#pragma once
#include <meridian/renewal_wheel.hpp>

namespace lab::daily {
// Only the one outstanding {at,0,place,0,0} reservation is eligible.
template<std::uint32_t MaxDelay,class WorkItem>
using TownWakes=meridian::RenewalWheel<MaxDelay,WorkItem>;
} // namespace lab::daily
