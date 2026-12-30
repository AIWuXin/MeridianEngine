#pragma once

#include <meridian/planet.hpp>
#include <memory>
#include <functional>
#include <span>
#include <vector>

namespace meridian::planet {

// Conservative fixed-level coverage for procedural objects, independent
// of texture residency. Returns false with an empty output if capped.
[[nodiscard]] bool cover(const Camera& camera,std::uint8_t level,double margin_px,
                         std::uint32_t max_cells,std::vector<Cell>& out);

struct TileBudget {
    std::uint32_t slots = 1024;      // Includes six permanent root tiles.
    std::uint32_t max_pending = 96;  // Outstanding asynchronous requests.
    std::uint8_t max_level = 18;
    double error_ratio = 1./128;     // Geometric error / face-space width.
    double split_px = 1.5;
    double merge_px = .75;
    double margin_px = 8.;
    // Allow lookahead to borrow any request slots left after the primary
    // pass. Keep useful in-flight pages across changes of predicted pose.
    bool buffered_prefetch=false;
    // Optional parent/child transition ending at split_px. Width in pixels
    // of geometric error, at most half split_px, never below merge_px.
    double blend_px=0.;
    // Permit individual children to take over a visible quadrant. Under
    // rapid zoom-out, prefer covering the wider view to requesting detail
    // that would disappear by the first predicted pose. Default preserves
    // the all-siblings residency rule for existing renderers.
    bool progressive=false;
};
struct TileRef {
    Cell cell;
    std::uint32_t slot;
    double error_px;
    bool stale;
    // When nonzero, blend at the same surface coordinate with the direct
    // parent's pinned page. Applies only to fully resident children.
    std::uint32_t parent_slot=UINT32_MAX;
    double parent_weight=0;
    // A missing quadrant may display the corresponding part of the
    // resident parent's texture. cell is the visible footprint. slot
    // and error_px refer to the actual source, returned by source().
    bool inherited=false;
    Cell source() const { return inherited?cell.parent():cell; }
};
struct TileRequest {
    Cell cell;
    std::uint64_t token;
    bool operator==(const TileRequest&) const = default;
};
struct TileStats {
    std::uint32_t resident{}, pending{}, pinned{}, draws{}, fallbacks{}, budget_limited{};
    std::uint64_t requested{}, loaded{}, canceled{}, evicted{}, late{};
    // A hit means a prefetched page was subsequently required by the main
    // view. Promotions count unfinished requests promoted to foreground.
    std::uint64_t speculative{}, forecast_hits{}, promotions{};
    std::uint32_t blending{}, inherited{};
};

// Immutable union of arbitrary quadtree cells, including mixed levels,
// duplicates and overlapping regions. Compile once outside the frame loop.
// Refresh uses one lookup per resident page and outstanding request.
class TileChanges {
public:
    TileChanges()=default;
    explicit TileChanges(std::span<const Cell> regions);
    [[nodiscard]] bool intersects(Cell cell) const;
    [[nodiscard]] std::size_t ranges() const noexcept { return intervals_.size(); }
private:
    friend class SurfaceLayer;
    struct Interval { std::uint64_t begin,end; };
    std::vector<Interval> intervals_;
};

// One planner per view. Resource slots are owned by the graphics backend.
// Initialize slots 0..5 with the six level-zero faces in enum order. After
// planning, draw only visible(). Worker threads must return their tickets to
// the planner thread before upload. Camera state is never sent to simulation.
class Tiles {
public:
    explicit Tiles(TileBudget budget = {});
    ~Tiles();
    Tiles(Tiles&&) noexcept;
    Tiles& operator=(Tiles&&) noexcept;
    Tiles(const Tiles&) = delete;
    Tiles& operator=(const Tiles&) = delete;

    // Returns newly issued loads, valid until the next plan. Ready parents
    // remain visible until all four children are resident by default. See
    // progressive for independent quadrants. Reversals cancel
    // obsolete requests. Outstanding jobs can use wanted() on the owner thread.
    // Optional lookahead can load descendants before their parents are
    // ready. It shares issuance, storage and pending limits with the main
    // view, using only unreserved slots. By default at most half of the
    // pending budget is speculative. buffered_prefetch can borrow more.
    std::span<const TileRequest> plan(const Camera& camera, std::uint32_t issue_limit,
                                      const Camera* lookahead=nullptr);
    // Predicted poses in temporal order, e.g. along a zoom
    // trajectory. All samples share one speculative allowance and their
    // common pages are pinned or requested only once. Normally the first
    // pose takes priority. During progressive zoom-out the widest upcoming
    // view can be covered first. Empty disables prediction.
    std::span<const TileRequest> plan_path(const Camera& camera,std::uint32_t issue_limit,
                                           std::span<const Camera> path);
    std::span<const TileRef> visible() const noexcept;
    bool wanted(TileRequest request) const;
    bool urgent(TileRequest request) const;
    // Call only with decoded, ready-to-upload data. On success fill the slot
    // before drawing again. Stale or canceled results cannot replace a tile.
    std::optional<std::uint32_t> complete(TileRequest request);
    // Call upload before publishing residency. On exception this ticket is
    // consumed. Plan again to retry. Upload must not mutate the planner or damage its
    // previous data when reporting failure.
    std::optional<std::uint32_t> complete(TileRequest request,
        const std::function<void(std::uint32_t)>& upload);
    void fail(TileRequest request);
    // Mark this region, its ancestors and descendants for refresh. Retain
    // old pixels until replacements are ready. Include adjacent cells if
    // an edit changes shared border samples.
    void invalidate(Cell region);
    void invalidate(const TileChanges& regions);
    TileStats stats() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian::planet
