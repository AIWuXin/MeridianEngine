#pragma once
#include <cstdint>

namespace meridian::detail {
// Place the low 32 bits in the even positions of a Morton key.
inline std::uint64_t spread_bits(std::uint32_t bits) noexcept {
    std::uint64_t v=bits;
    v=(v|(v<<16))&0x0000ffff0000ffffULL;
    v=(v|(v<<8)) &0x00ff00ff00ff00ffULL;
    v=(v|(v<<4)) &0x0f0f0f0f0f0f0f0fULL;
    v=(v|(v<<2)) &0x3333333333333333ULL;
    return (v|(v<<1))&0x5555555555555555ULL;
}
} // namespace meridian::detail
