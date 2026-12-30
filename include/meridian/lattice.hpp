#pragma once
#include <meridian/planet.hpp>

namespace meridian::planet {
using CellIndex=std::uint32_t;
inline constexpr CellIndex no_cell=UINT32_MAX;

// Dense addressing for a bounded local raster or the six faces of a globe.
// A grid itself owns no per-cell memory. IDs are row-major within each face.
// West, east, south and north are local to that face. Across a cube seam the
// side pointing back can rotate; use the returned ID, not an assumed offset.
class Lattice {
public:
    static Lattice globe(std::uint8_t level);
    static Lattice rectangle(std::uint32_t width,std::uint32_t height);
    [[nodiscard]] bool spherical() const noexcept { return level_!=255; }
    [[nodiscard]] std::uint32_t width() const noexcept { return width_; }
    [[nodiscard]] std::uint32_t height() const noexcept { return height_; }
    [[nodiscard]] std::uint32_t size() const noexcept { return count_; }
    // Spherical grids use Cell addresses. Rectangles use zero-based x,y.
    [[nodiscard]] CellIndex index(Cell c) const;
    [[nodiscard]] Cell cell(CellIndex i) const;
    [[nodiscard]] CellIndex index(std::uint32_t x,std::uint32_t y) const;
    // Order matches Side (west, east, south, north). Edges outside a local
    // rectangle are no_cell. The globe has exactly four neighbors everywhere.
    [[nodiscard]] std::array<CellIndex,4> neighbors(CellIndex i) const;
private:
    Lattice(std::uint32_t w,std::uint32_t h,std::uint8_t level);
    std::uint32_t width_,height_,count_;
    std::uint8_t level_;
};
} // namespace meridian::planet
