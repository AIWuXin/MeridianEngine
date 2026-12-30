#pragma once

#include <meridian/transit.hpp>

namespace meridian {

// A run describes count independent trips with consecutive ids, starting
// at first.id. Units, clocks and hops always refer to ONE trip. Runs can
// split at a decision limit or at any admission, including mid-departure.
struct ArrivalRun {
    Arrival first;
    std::uint32_t count;
    bool operator==(const ArrivalRun&) const = default;
};
struct AdmissionRun {
    Admission first;
    std::uint32_t count;
    bool operator==(const AdmissionRun&) const = default;
};

// heads.journeys[i] describes the first trip of lengths[i] consecutive ids.
// Ordered, disjoint, nonempty, maximal runs. Identity is the only varying
// field. An independent limit on expansion is required even after decoding.
struct TransitRuns {
    TransitState heads{};
    std::vector<std::uint32_t> lengths;
    bool operator==(const TransitRuns&) const = default;
    // Checks structural properties, not the graph or clocks. restore does
    // semantic validation. At most UINT32_MAX active trips per instance.
    [[nodiscard]] bool valid(std::uint32_t max_trips=UINT32_MAX) const noexcept;
    [[nodiscard]] TransitState expand(std::uint32_t max_trips) const;
    [[nodiscard]] static TransitRuns compress(TransitState rows);
};

// Offline handoff at a common step boundary. Each component must use
// consecutive node and edge numbers and keep both endpoints of every
// edge and trip local. Interleaved global trip ids are preserved. The
// routing policy must be shared; earliest needs a service in each part.
// These functions validate the partition, not the full journey history.
// Validate via restore before switching owners. With independent links
// and no global decision cap, separate steps equal a single joint step.
struct NetworkExtent {
    std::uint32_t nodes,links;
    bool operator==(const NetworkExtent&) const = default;
};
[[nodiscard]] std::vector<TransitRuns> partition_transit(const TransitRuns& whole,
    std::span<const NetworkExtent> layout);
[[nodiscard]] TransitRuns assemble_transit(std::span<const TransitRuns> parts);

struct RangeStats {
    std::size_t runs{};
    std::uint64_t splits{},decisions{},trips_decided{},admissions{},trips_admitted{};
};

// Single-writer solver for trips sharing an origin, destination, attributes
// and departure. Same admission semantics as Transit for the expanded ids.
// Only the representation is shared. A 5-seat departure can admit 5 out
// of 40 identical one-seat trips. A trip requesting 40 units is indivisible.
// If nearly every trip differs, prefer Transit or LocalTransit.
class RangeTransit {
public:
    RangeTransit(std::uint32_t nodes,std::vector<Link> links,std::uint32_t cache_limit=32);
    ~RangeTransit();
    RangeTransit(RangeTransit&&) noexcept;
    RangeTransit& operator=(RangeTransit&&) noexcept;
    RangeTransit(const RangeTransit&)=delete;
    RangeTransit& operator=(const RangeTransit&)=delete;

    [[nodiscard]] Tick now() const noexcept;
    [[nodiscard]] Tick next_action() const noexcept;
    [[nodiscard]] bool skip_to(Tick at) noexcept;
    [[nodiscard]] Traffic counts() const noexcept;
    [[nodiscard]] RangeStats stats() const noexcept;
    [[nodiscard]] const Routes& network() const noexcept;
    // Keeps one global queue per edge, including all inter-region links.
    [[nodiscard]] bool prepare_regions(std::span<const NodeId> sizes,
        std::span<const RouteProfile> profiles,RegionOptions options={},Executor* workers=nullptr);
    [[nodiscard]] bool set_directions(std::span<const DirectionTable> tables);
    // Static-cost route, also suitable for warming destination rows.
    [[nodiscard]] Hop route(NodeId from,NodeId to,RouteProfile profile={});
    void change(LinkId edge,Passage passage);
    void set_timetable(Timetable table);
    [[nodiscard]] const Timetable& timetable() const noexcept;
    // Reject a zero count, an invalid request, overlapping live ids, or
    // an overflowing last id / active count before accepting any trip.
    [[nodiscard]] bool submit(Request first,std::uint32_t count=1);
    [[nodiscard]] std::optional<Journey> find(TripId id) const noexcept;
    [[nodiscard]] std::size_t queue_size(LinkId edge) const;
    [[nodiscard]] std::uint64_t queue_load(LinkId edge) const;
    [[nodiscard]] std::optional<QueuePosition> queue_position(TripId id) const;

    // The budget counts individual decisions, regardless of grouping.
    // Outputs are maximal runs in ascending id order. As with Transit,
    // admitted trips lock in their due tick even if an edge later closes.
    [[nodiscard]] std::span<const ArrivalRun> step(std::uint32_t decision_limit=UINT32_MAX,
        std::vector<AdmissionRun>* admissions=nullptr,std::span<const std::uint8_t> filter={});
    [[nodiscard]] TransitRuns snapshot() const;
    // Rebuild queues from canonical runs without expanding their members.
    // Failure leaves the old instance intact. Caches and stats are transient.
    [[nodiscard]] bool restore(TransitRuns state);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace meridian
