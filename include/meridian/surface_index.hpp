#pragma once

#include <meridian/planet.hpp>
#include <memory>
#include <span>
#include <vector>

namespace meridian::planet {

struct Anchor {
    std::uint64_t id;
    Vec direction;
    double radius_m;               // Conservative projected sprite radius.
    double elevation_m=0;
    std::uint32_t category=~0u;
};
struct Visibility {
    double min_radius_px=0;
    double margin_px=0;
    std::uint32_t mask=~0u;
};
struct Sight {
    std::uint64_t id;
    Point pixel;
    double radius_px;
};
struct QueryStats {
    std::uint64_t nodes{},tested{},matched{};
};

// Immutable spatial version. Queries from multiple threads may share a
// version, using separate output vectors. Patches reuse the main tree and
// rebuild only the sparse overlay. Fold patches on a loader thread with
// compacted(). Results always have ascending stable ids, even after folding.
class SurfaceIndex {
public:
    explicit SurfaceIndex(std::vector<Anchor> entries={});
    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] std::size_t pending_edits() const noexcept;
    [[nodiscard]] std::size_t bytes() const noexcept;
    [[nodiscard]] const Anchor* find(std::uint64_t id) const noexcept;
    // Invalid coordinates, duplicate operations, and erasing a missing id
    // throw invalid_argument. The old version and its pointers remain valid.
    [[nodiscard]] SurfaceIndex edited(std::span<const Anchor> upserts,
                                      std::span<const std::uint64_t> removals={}) const;
    [[nodiscard]] SurfaceIndex compacted() const;
    // The anchor must face the camera. The projected square of radius r
    // around it must intersect the viewport expanded by margin_px.
    QueryStats visible(const Camera& camera,Visibility filter,std::vector<Sight>& out) const;
    // Arc distance to the ground anchor, independent of height or symbol size.
    QueryStats nearby(Vec direction,double arc_m,double planet_radius_m,
                      std::uint32_t mask,std::vector<std::uint64_t>& out) const;
private:
    struct Impl;
    explicit SurfaceIndex(std::shared_ptr<const Impl> impl);
    std::shared_ptr<const Impl> impl_;
};
} // namespace meridian::planet
