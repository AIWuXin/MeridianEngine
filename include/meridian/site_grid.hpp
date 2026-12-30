#pragma once

#include <meridian/archive.hpp>
#include <memory>
#include <vector>

namespace meridian {

// Signed local coordinates. A layer is an independent occupancy plane.
// Rectangles are half-open. Id zero denotes vacant ground.
struct Plot {
    std::uint64_t id;
    std::int32_t x,y;
    std::uint32_t width,height;
    std::int32_t layer=0;
    bool operator==(const Plot&) const = default;
};
struct GridLimits {
    std::uint64_t cells=16'000'000;
    std::uint32_t pages=65'536;
    std::uint32_t plots=2'000'000;
};
enum class PlacementError : std::uint8_t { none, invalid, missing, duplicate, occupied, capacity, stale };
struct Placement {
    PlacementError error;
    std::uint64_t requested=0,occupant=0;
    std::int32_t x=0,y=0;
    bool accepted() const noexcept { return error==PlacementError::none; }
};

// Allocates only touched 32 x 32 pages. A single transaction can remove
// old footprints and place replacements (including swaps). Placements
// have deterministic id order and row-major conflict diagnostics.
class SiteGrid {
public:
    explicit SiteGrid(GridLimits limits={});
    ~SiteGrid();
    SiteGrid(SiteGrid&&) noexcept;
    SiteGrid& operator=(SiteGrid&&) noexcept;
    SiteGrid(const SiteGrid&)=delete;
    SiteGrid& operator=(const SiteGrid&)=delete;
    [[nodiscard]] std::uint64_t owner(std::int32_t x,std::int32_t y,std::int32_t layer=0) const noexcept;
    [[nodiscard]] const Plot* find(std::uint64_t id) const noexcept;
    [[nodiscard]] std::uint64_t occupied() const noexcept;
    [[nodiscard]] std::size_t pages() const noexcept;
    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] Placement preview(std::span<const Plot> add,
                                    std::span<const std::uint64_t> remove={}) const;
    [[nodiscard]] Placement apply(std::span<const Plot> add,
                                  std::span<const std::uint64_t> remove={});
    [[nodiscard]] std::vector<Plot> snapshot() const;
    void write(ArchiveWriter& out,std::uint32_t tag) const;
    static SiteGrid read(ArchiveReader& in,std::uint32_t tag,GridLimits limits={});
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
