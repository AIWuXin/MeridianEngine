#pragma once

#include <meridian/planet.hpp>
#include <memory>
#include <span>
#include <vector>

namespace meridian::planet {

class SurfaceTotals;

// Immutable locations in caller order. The ordinal identifies a source.
// Coincident sources are distinct. One layout can be shared by many fields
// and many frames, without rebuilding its order as the camera changes.
class SurfaceLayout {
    struct Data;
    std::shared_ptr<const Data> data_;
    friend class SurfaceTotals;
public:
    explicit SurfaceLayout(std::span<const Vec> anchors);
    [[nodiscard]] std::uint32_t size() const noexcept;
    [[nodiscard]] std::size_t bytes() const noexcept;
    [[nodiscard]] Vec anchor(std::uint32_t ordinal) const;
    // The measure is extensive, e.g. a count or a quantity. Supply exactly
    // one value per anchor. The total must fit in uint64_t. Compute a rate
    // as a quotient of two independent measures after summation.
    [[nodiscard]] SurfaceTotals measure(std::span<const std::uint64_t> values) const;
};

struct CellTotal {
    std::uint64_t units=0;
    std::uint32_t sources=0;
    // Lower weighted median in Morton order. First member if all weights
    // are zero, UINT32_MAX for an empty cell. Always an actual input site.
    std::uint32_t representative=UINT32_MAX;
    bool operator==(const CellTotal&) const = default;
};

// Immutable prefix sums over a shared layout. No nodes allocated for empty
// space. Arbitrary cells from a non-overlapping tile cover can be measured
// independently on any thread; a parent equals its four children exactly.
class SurfaceTotals {
    struct Data;
    std::shared_ptr<const Data> data_;
    explicit SurfaceTotals(std::shared_ptr<const Data> data);
    friend class SurfaceLayout;
public:
    [[nodiscard]] std::uint64_t total() const noexcept;
    [[nodiscard]] std::size_t bytes() const noexcept; // Excludes shared layout.
    [[nodiscard]] SurfaceLayout layout() const noexcept;
    [[nodiscard]] CellTotal query(Cell cell) const;
    // Ordinals sorted by Morton key, then by ordinal. Borrowed for the
    // lifetime of any owner of the underlying layout.
    [[nodiscard]] std::span<const std::uint32_t> members(Cell cell) const;
};
} // namespace meridian::planet
