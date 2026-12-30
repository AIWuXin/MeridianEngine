#pragma once
#include <meridian/access.hpp>
#include <memory>

namespace meridian::planet {
using StopId=std::uint32_t;
inline constexpr StopId no_stop=UINT32_MAX;
enum class SegmentKind : std::uint8_t { crossing, feeder };
struct Segment {
    StopId from,to;
    SegmentKind kind;
    std::uint64_t cost;
    bool operator==(const Segment&) const=default;
};
struct Waypoint {
    CellIndex cell;
    std::uint64_t cost; // Cumulative, starting at zero at Segment::from.
    bool operator==(const Waypoint&) const=default;
};
struct SegmentPosition {
    CellIndex a,b;
    double fraction; // Position within the single grid step [a,b].
};

// Immutable snapshot of a terminal graph and its physical traces. The stop
// list order defines durable ids. Each active terminal must have a stop.
// Other reachable stops connect to their own nearest terminal. Multiple
// stops on the same terminal use the first as their hub, with zero grid
// cost for the feeder. The host adds local approach time before routing.
//
// Geometry remains valid after a field edit or destruction of the field.
// Segment ids are local to this snapshot. They are not persistent identities
// across rebuilds. Retain old geometry for already departed journeys.
class CorridorGraph {
public:
    CorridorGraph(const AccessMap& map,std::span<const CellIndex> stops,
                  std::uint64_t max_samples=16'777'216);
    [[nodiscard]] Lattice grid() const noexcept { return grid_; }
    [[nodiscard]] std::span<const CellIndex> stops() const noexcept { return stops_; }
    // no_stop for a blocked or unserved stop. Isolated stops have no links.
    [[nodiscard]] StopId hub(StopId stop) const { return hubs_.at(stop); }
    // Unordered terminal pairs in canonical cell order, then feeders in
    // stop order. Reverse traversal reuses the same trace in reverse.
    [[nodiscard]] std::span<const Segment> segments() const noexcept { return segments_; }
    [[nodiscard]] std::span<const Waypoint> trace(std::size_t id) const;
    // Interpolate by cumulative effort, rather than by hop count.
    // t must be in [0,1]. Exact endpoints stay on their own cell.
    [[nodiscard]] SegmentPosition position(std::size_t id,double t) const;
    [[nodiscard]] std::uint64_t samples() const noexcept { return points_.size(); }
    [[nodiscard]] std::uint64_t storage_bytes() const noexcept;
private:
    Lattice grid_;
    std::vector<CellIndex> stops_;
    std::vector<StopId> hubs_;
    std::vector<Segment> segments_;
    std::vector<std::size_t> offsets_;
    std::vector<Waypoint> points_;
};
// Stable geometry ids across up to 64 revisions of one lattice. Inputs
// must use identical stop addresses in identical order. A changed trace
// (including a changed cumulative cost) gets a separate id, even when the
// endpoints match. First occurrence determines id, starting at layer zero.
struct CatalogEntry {
    Segment segment;
    std::uint64_t layers;
    bool available(std::uint32_t layer) const noexcept {
        return layer<64 && (layers&(std::uint64_t{1}<<layer));
    }
};
class CorridorCatalog {
public:
    using Layer=std::shared_ptr<const CorridorGraph>;
    explicit CorridorCatalog(std::vector<Layer> layers,
                             std::uint64_t max_references=16'777'216);
    [[nodiscard]] std::span<const CatalogEntry> entries() const noexcept { return entries_; }
    [[nodiscard]] std::size_t layers() const noexcept { return graphs_.size(); }
    [[nodiscard]] const CorridorGraph& layer(std::size_t i) const { return *graphs_.at(i); }
    // Original local segment ordinal -> common catalog id.
    [[nodiscard]] std::span<const std::uint32_t> ids(std::size_t i) const { return ids_.at(i); }
    [[nodiscard]] std::span<const Waypoint> trace(std::size_t id) const;
    [[nodiscard]] SegmentPosition position(std::size_t id,double t) const;
    // Additional payload, excluding the original graphs and allocator metadata.
    [[nodiscard]] std::uint64_t storage_bytes() const noexcept;
private:
    struct Reference { std::uint32_t layer, local; };
    std::vector<Layer> graphs_;
    std::vector<CatalogEntry> entries_;
    std::vector<Reference> sources_;
    std::vector<std::vector<std::uint32_t>> ids_;
};

} // namespace meridian::planet
