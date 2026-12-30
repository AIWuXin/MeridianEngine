#pragma once
#include <meridian/planet.hpp>
#include "interleave.hpp"

namespace meridian::planet::detail {
// Six sorted runs, one per cube face. A cell is a contiguous range of
// 56-bit interleaved leaf coordinates within its run.
inline std::uint64_t spread(std::uint32_t v) noexcept {
    return meridian::detail::spread_bits(v);
}
inline std::uint64_t first_leaf(Cell c) noexcept {
    return (static_cast<std::uint64_t>(c.face)<<56) |
        ((spread(c.x)|(spread(c.y)<<1))<<(2*(28-c.level)));
}
inline std::uint64_t code(Vec direction) {
    return first_leaf(Cell::locate(direction,28));
}
} // namespace meridian::planet::detail
