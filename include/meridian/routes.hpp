#pragma once

#include <meridian/cow_block.hpp>

#include <compare>
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

namespace meridian {
namespace detail {struct DirectionCursor;}
class DirectionTable;
class Executor;
using NodeId = std::uint32_t;
using LinkId = std::uint32_t;
inline constexpr LinkId no_link = UINT32_MAX;

struct Passage {
    std::uint32_t ticks = 1;              // Positive, fixed on entry.
    std::uint32_t capacity = 1;           // Units admitted per tick. 0 = closed.
    std::uint32_t access = UINT32_MAX;    // At least one matching bit required.
    std::uint32_t penalty = 0;            // Path cost only. Not physical time.
    bool operator==(const Passage&) const = default;
};
struct Link {
    NodeId from, to;
    Passage passage;
    bool operator==(const Link&) const = default;
};
struct Hop {
    LinkId via = no_link;                 // Also no_link when already there.
    std::uint64_t cost = UINT64_MAX;
    [[nodiscard]] bool reachable() const noexcept { return cost != UINT64_MAX; }
    bool operator==(const Hop&) const = default;
};
// A prepared access mask and the minimum capacity of every edge in a path.
// Other loads may use the same metric when all admissible edges are identical.
struct RouteProfile {
    std::uint32_t access=UINT32_MAX,units=1;
    auto operator<=>(const RouteProfile&) const=default;
};
inline constexpr std::uint32_t max_route_profiles=4;
// Optional index for a connected graph made of contiguous node ranges.
// The payload limit includes the destination cache and query workspace.
struct RegionOptions {
    std::uint32_t destinations=32; // per profile, at most the number of nodes
    std::uint64_t max_bytes=64ull<<20;
};
struct RegionStats {
    std::uint32_t regions{},gates{},crossings{},profiles{},destinations{};
    std::uint64_t payload_bytes{},queries{},hits{},builds{},evictions{};
    std::uint64_t region_rebuilds{},target_rebuilds{},gate_searches{};
};
struct RouteStats {
    std::uint64_t hits{}, builds{}, evictions{};
    std::uint64_t repaired_trees{}, invalidated_nodes{}, expanded_nodes{};
    std::uint64_t shortcut_arcs{}, triangles{}, customizations{}, shortcut_queries{};
    std::uint64_t label_updates{}, profile_evictions{}, overlay_refreshes{};
    std::uint64_t indexed_nodes{}, label_capacity{}, indexed_profiles{}, equivalent_queries{};
    std::uint64_t compact_profiles{},local_profiles{}; // Exact 16/32-bit labels, and the 16-bit subset.
    std::uint64_t hub_profiles{},hub_entries{},hub_bytes{},hub_queries{};
    std::uint64_t direction_tables{},active_tables{},direction_bytes{},direction_queries{};
};

// Read-only adjacency in link ID order, including closed edges. Parallel
// edges remain distinct. A borrowed view follows the underlying topology
// through passage edits and moves, and expires with that topology.
class LinkRows {
public:
    [[nodiscard]] NodeId nodes() const noexcept {return nodes_;}
    [[nodiscard]] std::span<const LinkId> at(NodeId node) const {
        if (node>=nodes_) throw std::out_of_range("route adjacency node");
        return {edges_+begin_[node],begin_[node+1]-begin_[node]};
    }
private:
    friend class Routes;
    explicit LinkRows(NodeId nodes,const LinkId* offsets) noexcept
        :nodes_(nodes),begin_(offsets),edges_(offsets+nodes+1) {}
    NodeId nodes_;
    const LinkId* begin_;
    const LinkId* edges_;
};

// Reverse shortest-path trees shared by destination and access mask.
// Cache hits and bounded LRU evictions have no influence on path choice.
// Single writer. When reading from several threads use independent caches.
class Routes {
public:
    Routes(std::uint32_t nodes, std::vector<Link> links, std::uint32_t cache_limit = 32);
    ~Routes();
    Routes(Routes&&) noexcept;
    Routes& operator=(Routes&&) noexcept;
    Routes(const Routes&) = delete;
    Routes& operator=(const Routes&) = delete;

    [[nodiscard]] std::uint32_t nodes() const noexcept;
    // Read-only passage data. Reacquire after modifying the graph.
    // Incoming and outgoing LinkRows keep their fixed topology.
    [[nodiscard]] std::span<const Link> links() const noexcept;
    [[nodiscard]] LinkRows incoming() const noexcept;
    [[nodiscard]] LinkRows outgoing() const noexcept;
    [[nodiscard]] RouteStats stats() const noexcept;
    // Consecutive, nonempty node ranges covering the graph exactly.
    // Edges may cross ranges freely and keep their original global IDs.
    // Zero, repeated or invalid profiles are rejected. An over-budget
    // build returns false and retains the old index. Two empty spans
    // release it. workers is borrowed only for this call.
    [[nodiscard]] bool prepare_regions(std::span<const NodeId> sizes,
        std::span<const RouteProfile> profiles,RegionOptions options={},Executor* workers=nullptr);
    [[nodiscard]] RegionStats region_stats() const noexcept;
    // Optional precomputation for dispersed destinations. This convenience
    // method prepares one unit-sized profile and replaces any previous set.
    // Returns false when the topology exceeds the index's bounded workspace.
    // Reverse trees remain available and always produce identical hops.
    [[nodiscard]] bool prepare_shortcuts(std::uint32_t access = UINT32_MAX,
                                         std::span<const LinkId> frequent = {});
    // One shared topology, up to four access/capacity metrics, a combined
    // 32 MiB destination-label budget. All metrics see the same hot link ids.
    [[nodiscard]] bool prepare_profiles(std::span<const RouteProfile> profiles,
                                        std::span<const LinkId> frequent = {});
    // Optional two-hop labels for many distinct destinations.
    // Call after preparing shortcuts/profiles. The additional payload cap
    // is shared across profiles. Returns false if no index is prepared or
    // the build would exceed the memory or comparison limit. Any existing
    // solver remains usable. Changes to frequent links preserve the labels.
    // A cost/eligibility change on another link drops the affected labels.
    [[nodiscard]] bool prepare_hubs(std::uint64_t max_bytes=64ull<<20);
    // Optional shared tables for repeated first-hop requests. Endpoints
    // must match in original edge order. A table is used only while ALL
    // costs and admissible edges match its profile. Other queries use
    // the usual exact solver. An empty span releases all tables.
    [[nodiscard]] bool set_directions(std::span<const DirectionTable> tables);
    // An indivisible request must fit on every edge. Queries outside the
    // prepared profiles use exact capacity-aware reverse trees.
    [[nodiscard]] Hop next(NodeId start, NodeId destination, std::uint32_t access = UINT32_MAX,
                           std::uint32_t units = 1);
    // Identical choice to next(...).via for admission-only callers. The
    // returned no_link covers both an unreachable and a completed trip.
    [[nodiscard]] LinkId first_link(NodeId start,NodeId destination,
                                    std::uint32_t access=UINT32_MAX,std::uint32_t units=1);
    // Fixed endpoints, mutable costs, masks and admission rates. Equal-cost
    // alternatives use the lowest link index, including after online edits.
    void change(LinkId link, Passage passage);
private:
    friend class Transit;
    CowBlock<std::vector<Link>> freeze_links() const noexcept;
    void inherit_directions(const Routes& old);
    detail::DirectionCursor direct_table() noexcept;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
