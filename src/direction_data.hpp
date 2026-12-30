#pragma once
#include <meridian/directions.hpp>

namespace meridian::detail {
struct DirectionData {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    struct Edge { NodeId from,to; U32 cost; };
    // Each source has a short ordinal in a destination's row. Codes never
    // straddle words. Zero is reserved for an unreachable/completed trip.
    struct Cell { U32 word,shift,mask,base; };
    RouteProfile profile;
    U32 count{},stride{};
    U64 bytes{};
    std::vector<Edge> edges;
    std::vector<Cell> source;
    std::vector<U32> row,packed;
    std::vector<LinkId> choices;
    U32 weight(Passage p) const noexcept {
        return (p.access&profile.access) && p.capacity>=profile.units?p.ticks+p.penalty:0;
    }
    std::optional<LinkId> get(NodeId from,NodeId to) const noexcept {
        if (from>=source.size() || to>=row.size() || row[to]==UINT32_MAX) return std::nullopt;
        const auto s=source[from];
        if (!s.mask) return no_link;
        auto code=(packed[std::size_t{row[to]}*stride+s.word]>>s.shift)&s.mask;
        return code?choices[s.base+(code-1)]:no_link;
    }
};
struct Binding {
    std::shared_ptr<const DirectionData> data;
    std::uint32_t differences;
};
} // namespace meridian::detail
