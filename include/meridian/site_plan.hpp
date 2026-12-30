#pragma once
#include <meridian/site_grid.hpp>
#include <optional>
#include <span>

namespace meridian {

// The caller owns the meaning of token, for example a catalogue entry.
// The grid routes conflicts by footprint even when the token is unchanged.
struct SiteRecord {
    Plot plot;
    std::uint64_t token=0;
    bool operator==(const SiteRecord&) const = default;
};

// A batch is a set of compare-and-replace operations on different ids.
// Null means absent. Relocation keeps the id. A stale edit changes nothing.
struct SiteEdit {
    std::optional<SiteRecord> before,after;
    [[nodiscard]] std::uint64_t id() const noexcept {
        return before ? before->plot.id : after ? after->plot.id : 0;
    }
    bool operator==(const SiteEdit&) const = default;
};

struct SitePatch {
    std::uint64_t base=0;  // Caller-defined identity of the generated layout.
    std::vector<SiteEdit> edits; // One net change per id, in ascending order.
    bool operator==(const SitePatch&) const = default;
    void write(ArchiveWriter& out,std::uint32_t tag) const;
    static SitePatch read(ArchiveReader& in,std::uint32_t tag,std::uint32_t max_edits);
};

// Inclusive local grid coordinates. A reversed axis describes an empty
// query. Inclusive ends keep both INT32_MAX and the full domain usable.
struct SiteBox {
    std::int32_t x0=INT32_MIN,y0=INT32_MIN,x1=INT32_MAX,y1=INT32_MAX;
    [[nodiscard]] bool empty() const noexcept { return x0>x1 || y0>y1; }
    bool operator==(const SiteBox&) const = default;
};
struct SiteCoverage {
    std::uint64_t cells{};  // Clipped to the box, summed across layers.
    std::uint32_t plots{};  // Each intersecting footprint counts once.
    bool operator==(const SiteCoverage&) const = default;
};
struct SiteScan {
    std::uint32_t pages{},tested{}; // Leaves visited and individual plots examined.
};

// Immutable, independently owned read model for a SitePlan. Readers may
// keep old views across any edit, restore, eviction or destruction of the
// plan. The authoritative occupancy grid is never shared with the reader.
class SiteView {
public:
    SiteView() noexcept = default;
    // Clears out. Results in Morton order of 32x32 origin pages, then id.
    // A plot can straddle many pages, but is returned at most once.
    SiteScan query(SiteBox box,std::vector<SiteRecord>& out) const;
    [[nodiscard]] SiteCoverage coverage(SiteBox box={}) const noexcept;
    [[nodiscard]] std::optional<SiteRecord> at(std::int32_t x,std::int32_t y,
                                               std::int32_t layer=0) const noexcept;
    // Sorted by id. Cross-page relocations appear as a single replacement.
    // The caller must compare views of the same site and id namespace.
    [[nodiscard]] std::vector<SiteEdit> changes_from(const SiteView& previous) const;
    [[nodiscard]] std::size_t pages() const noexcept;
    [[nodiscard]] std::size_t shared_pages(const SiteView& other) const noexcept;
    [[nodiscard]] std::size_t bytes() const noexcept; // Reachable payload, including shared pages.
private:
    friend class SitePlan;
    struct Node;
    std::shared_ptr<const Node> root_;
    static SiteView build(std::span<const SiteRecord> rows);
    SiteView changed(std::span<const SiteEdit> edits,bool reverse) const;
};

// One loaded site. Rebuild from a generated baseline plus a sparse patch.
// Undo/redo retain bounded history of successful transactions in RAM only.
// Save the patch before eviction. A restored site has empty history.
class SitePlan {
public:
    explicit SitePlan(std::uint64_t base=0,std::vector<SiteRecord> original={},
                      GridLimits limits={},std::uint32_t max_history=128);
    ~SitePlan();
    SitePlan(SitePlan&&) noexcept;
    SitePlan& operator=(SitePlan&&) noexcept;
    SitePlan(const SitePlan&)=delete;
    SitePlan& operator=(const SitePlan&)=delete;
    [[nodiscard]] const SiteGrid& grid() const noexcept;
    // Pointers to records are borrowed until the next successful mutation.
    [[nodiscard]] const SiteRecord* find(std::uint64_t id) const noexcept;
    [[nodiscard]] std::vector<SiteRecord> records() const;
    // Owner thread only. The first call builds an index. Subsequent calls
    // just share a root. Edits path-copy affected origin pages on commit.
    [[nodiscard]] SiteView view();
    [[nodiscard]] Placement preview(std::span<const SiteEdit> batch) const;
    [[nodiscard]] Placement apply(std::span<const SiteEdit> batch);
    [[nodiscard]] bool can_undo() const noexcept;
    [[nodiscard]] bool can_redo() const noexcept;
    [[nodiscard]] bool undo();
    [[nodiscard]] bool redo();
    [[nodiscard]] std::size_t changes() const noexcept;
    [[nodiscard]] SitePatch patch() const;
    // Validates every precondition against the original site. A failed
    // restore preserves current occupancy, edits, and both history stacks.
    [[nodiscard]] bool restore(const SitePatch& patch);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
