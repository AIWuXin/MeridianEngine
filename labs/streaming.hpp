#pragma once
#include <meridian/tiles.hpp>

namespace lab::streaming {
using namespace meridian::planet;
inline constexpr std::uint32_t slots=4096;
inline constexpr std::uint64_t decoded_bytes=64ull<<20;
inline TileBudget budget() {
    TileBudget b;
    b.slots=slots;
    b.max_level=22;
    b.max_pending=384;
    b.error_ratio=1./320;
    b.buffered_prefetch=true;
    b.blend_px=.14;
    b.progressive=true;
    return b;
}
struct Allowance {std::uint32_t issue,upload;};
inline Allowance allowance(Viewport view) noexcept {
    const auto area=std::uint64_t{view.width}*view.height;
    if (area<=1920*1080) return {40,24};
    if (area<=2560*1440) return {64,40};
    return {120,72};
}
} // namespace lab::streaming
