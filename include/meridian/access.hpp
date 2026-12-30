#pragma once
#include <meridian/lattice.hpp>
#include <memory>
#include <span>
#include <vector>

namespace meridian::planet {
// Movement is undirected. Zero blocks a cell. A terminal can be inactive
// behind an obstacle, and becomes available again when its cost is positive.
// The step cost is ceil((a.effort + b.effort) / 2). Units belong to the host.
struct TravelCell {
    std::uint32_t effort=1;
    bool terminal=false;
    bool operator==(const TravelCell&) const=default;
};
struct Access {
    std::uint64_t cost=UINT64_MAX;
    CellIndex terminal=no_cell;
    CellIndex next=no_cell;
    [[nodiscard]] bool reachable() const noexcept { return terminal!=no_cell; }
    bool operator==(const Access&) const=default;
};
struct TravelEdit {
    CellIndex index;
    TravelCell before,after;
};
struct AccessStats {
    std::uint32_t invalidated{},expanded{},peak_frontier{};
};
// An exact walk between two adjacent service areas. Follow x and y toward
// their terminals a and b. This is the cheapest such border connection,
// not an all-pairs shortest-path promise for the reduced graph.
struct Corridor {
    CellIndex a,b,x,y;
    std::uint64_t cost;
    bool operator==(const Corridor&) const=default;
};

// A weighted multi-source shortest-path field. Ties use terminal index,
// then local next step. Apply obstacle, effort and terminal changes together.
// Cells outside the reverse dependency trees retain their labels unless an
// improved path reaches them. Single owner, no camera or renderer dependency.
class AccessMap {
public:
    AccessMap(Lattice grid,std::vector<TravelCell> cells);
    ~AccessMap();
    AccessMap(AccessMap&&) noexcept;
    AccessMap& operator=(AccessMap&&) noexcept;
    AccessMap(const AccessMap&)=delete;
    AccessMap& operator=(const AccessMap&)=delete;
    [[nodiscard]] Lattice grid() const noexcept;
    [[nodiscard]] std::span<const TravelCell> cells() const noexcept;
    [[nodiscard]] std::span<const Access> labels() const noexcept;
    [[nodiscard]] AccessStats stats() const noexcept;
    [[nodiscard]] std::uint64_t storage_bytes() const noexcept;

    // Reject invalid indices, stale old values and duplicate edits, even
    // when the duplicates agree. A rejected batch changes no observable state.
    [[nodiscard]] bool apply(std::span<const TravelEdit> edits);
    // Unique conservative affected set for the last accepted update, including
    // changed inputs. Valid until the next accepted edit. Empty after build.
    [[nodiscard]] std::span<const CellIndex> affected() const noexcept;
    // Returns false with an empty output for an unreachable start.
    [[nodiscard]] bool path(CellIndex start,std::vector<CellIndex>& out) const;
    // At most one canonical link per unordered terminal pair. Sorted by a,b.
    void corridors(std::vector<Corridor>& out) const;
    // Incremental graph refresh. Remove all old links incident to these
    // terminals, then insert affected_corridors(). The list includes vanished
    // terminals, is sorted, and is valid until the next accepted edit.
    [[nodiscard]] std::span<const CellIndex> changed_terminals() const noexcept;
    void affected_corridors(std::vector<Corridor>& out) const;
    // Revalidates endpoints, adjacency and distance before expanding.
    [[nodiscard]] bool path(Corridor link,std::vector<CellIndex>& out) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian::planet
