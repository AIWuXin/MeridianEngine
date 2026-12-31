#pragma once
#include <cstdint>

namespace river {
// Application rule. Change this line, rebuild Rivergate alone and replay both
// branches from a new S0. Old saves reject a different recipe signature.
inline constexpr std::uint32_t work_ticks = 4;
static_assert(work_ticks>=1 && work_ticks<=32);
inline constexpr std::uint64_t content=0x5249560300000000ULL|work_ticks;
} // namespace river
