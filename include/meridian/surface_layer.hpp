#pragma once

#include <meridian/tiles.hpp>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace meridian::planet {

// Cells at the requested resolution whose CENTER lies within a spherical
// cap, compressed by joining complete sibling quartets. Radius in radians,
// (0,pi]. Results are in face and Morton order. Across seams no wrapping
// or special ordering is required. If the compact output exceeds the cap,
// return false with empty output. Callers choose the semantic resolution.
[[nodiscard]] bool cover_cap(Vec direction,double radians,std::uint8_t level,
    std::uint32_t max_cells,std::vector<Cell>& out);

// Zero clears the override. The host supplies the meaning of other codes.
struct LayerWrite {
    Cell cell;
    std::uint32_t value;
    bool operator==(const LayerWrite&) const=default;
};
// Canonical half-open range of level-28 leaves. Face index in bits 56+,
// 28 pairs of Morton bits (x even, y odd). Adjacent equal runs coalesce
// even at face boundaries. Gaps are zero. Serialize fields, never padding.
struct LayerRun {
    std::uint64_t begin,end;
    std::uint32_t value;
    bool operator==(const LayerRun&) const=default;
};
struct LayerSample {
    std::uint64_t marked,leaves; // Parameter-space counts, not square metres.
    std::uint32_t center;        // Higher x/y on a centerline tie.
    bool uniform;                // All leaves have the center value.
    bool operator==(const LayerSample&) const=default;
};

// An immutable, sparse, categorical overlay independent of texture
// residency. Copies share all data. Publish a NEW value on the owner
// thread. Readers, including asynchronous decoders, keep their version.
class SurfaceLayer {
    struct Data;
    std::shared_ptr<const Data> data_;
    explicit SurfaceLayer(std::shared_ptr<const Data> data);
public:
    SurfaceLayer();
    static constexpr std::uint64_t end_key=std::uint64_t{6}<<56;
    // Last write in the supplied order wins, including nested cells.
    // Invalid cells throw before producing a version. No in-place mutation.
    [[nodiscard]] SurfaceLayer painted(std::span<const LayerWrite> writes) const;
    [[nodiscard]] std::uint32_t at(Vec direction) const;
    // Engaged zero denotes entirely clear. Empty optional denotes mixed.
    [[nodiscard]] std::optional<std::uint32_t> uniform(Cell area) const;
    [[nodiscard]] LayerSample sample(Cell area) const;
    // Row-major (x fast) samples at area.level + depth, 4^depth elements.
    // Starts at local south-west, like Cell::sample(u,v). Depth <= 28-level.
    void raster(Cell area,std::uint8_t depth,std::span<LayerSample> out) const;
    // Exact net difference, including changes between nonzero codes.
    // Suitable for Tiles::invalidate and TileStream::invalidate when the
    // decoder depends only on values inside the decoded cell.
    [[nodiscard]] TileChanges changes_from(const SurfaceLayer& previous) const;
    [[nodiscard]] std::size_t runs() const noexcept;
    [[nodiscard]] std::size_t pages() const noexcept;
    [[nodiscard]] std::size_t shared_pages(const SurfaceLayer& other) const noexcept;
    [[nodiscard]] std::size_t bytes() const noexcept; // Includes shared storage once per view.
    [[nodiscard]] std::vector<LayerRun> snapshot() const;
    // Reject zero/empty/overlapping/unsorted/unmerged or out-of-range runs.
    [[nodiscard]] static SurfaceLayer from_runs(std::span<const LayerRun> runs);
};
} // namespace meridian::planet
