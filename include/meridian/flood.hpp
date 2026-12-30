#pragma once
#include <meridian/lattice.hpp>
#include <span>
#include <vector>

namespace meridian::planet {
using Elevation=std::int32_t;
inline constexpr Elevation sealed=INT32_MAX;
struct Sill {
    CellIndex a,b;
    Elevation crest;
};

// Static equilibrium for a common level at one or more outlets. A sample
// becomes connected at the smallest possible maximum height along a path to
// any outlet. All heights are caller-defined integer units in one datum.
// "sealed" excludes a cell or closes an edge, even at the maximum level.
// No fluid velocities, rainfall physics or persistence in isolated pools.
class FloodMap {
public:
    FloodMap(Lattice grid,std::span<const Elevation> ground,
             std::span<const CellIndex> outlets,std::span<const Sill> barriers={});
    [[nodiscard]] Lattice grid() const noexcept { return grid_; }
    [[nodiscard]] Elevation threshold(CellIndex i) const { return level_.at(i); }
    [[nodiscard]] bool wet(CellIndex i,Elevation surface) const;
    // A deterministic path to an outlet. Outlets point to themselves.
    // Unreachable samples have no_cell and never appear in the wet order.
    [[nodiscard]] CellIndex downstream(CellIndex i) const { return next_.at(i); }
    [[nodiscard]] std::span<const CellIndex> connected(Elevation surface) const;
    // A zero-copy slice of exactly the arrivals or withdrawals as a level
    // changes. Both directions are ordered by rising threshold. Process an
    // entire level atomically when interpreting a physical state.
    [[nodiscard]] std::span<const CellIndex> changes(Elevation before,Elevation after) const;
    // Sum nonnegative inputs over the outlet forest in O(number of cells).
    // A blocked or isolated component retains its own per-cell values.
    // Throws on overflow or a size mismatch, leaving the input unchanged.
    [[nodiscard]] std::vector<std::uint64_t> accumulate(
        std::span<const std::uint64_t> weights) const;
    [[nodiscard]] std::uint64_t storage_bytes() const noexcept;
private:
    Lattice grid_;
    std::vector<Elevation> level_;
    std::vector<CellIndex> next_,order_;
};
} // namespace meridian::planet
