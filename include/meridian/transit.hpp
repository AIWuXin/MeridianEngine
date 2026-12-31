#pragma once

#include <meridian/routes.hpp>
#include <meridian/time.hpp>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace meridian {
using TripId = std::uint64_t;
struct Request {
    TripId id;
    NodeId origin, destination;
    std::uint32_t access = UINT32_MAX;
    std::uint32_t priority = 0;  // Smaller ranks first, then queue age and id.
    std::uint32_t units = 1;     // Indivisible edge capacity, always positive.
    bool operator==(const Request&) const = default;
};
enum class Stage : std::uint8_t { pending, queued, moving, blocked };

struct Journey {
    Request request;
    NodeId node;                 // Last reached node, including while moving.
    Stage stage;
    LinkId link;
    Tick start, ready, entered, due;
    Tick waited;                 // Accrued on admission. Excludes current wait.
    Tick hops;
    bool operator==(const Journey&) const = default;
};
// A committed entry into an edge. These times survive later edits.
struct Admission {
    TripId id;
    LinkId link;
    std::uint32_t units;
    Tick entered,due;
    bool operator==(const Admission&) const = default;
};
struct Arrival {
    TripId id;
    Tick start, finish, waited;
    Tick hops;
    bool operator==(const Arrival&) const = default;
};
// Repeated departures. Offset zero means a departure at absolute tick 0.
// Period must be positive. Offsets are strictly increasing, nonempty and
// smaller than period. Edges not listed continue to operate every tick.
struct Departures {
    LinkId link;
    std::uint32_t period;
    std::vector<std::uint32_t> offsets;
    bool operator==(const Departures&) const = default;
};
enum class ServiceRouting : std::uint32_t {
    fixed_cost, // Usual static time + price. Wait for the chosen service.
    earliest    // Physical travel time including timetable waits, no price.
};
struct Timetable {
    std::vector<Departures> lines; // Strictly increasing link ids.
    ServiceRouting routing=ServiceRouting::fixed_cost;
    [[nodiscard]] bool valid(std::size_t links) const noexcept;
    bool operator==(const Timetable&) const = default;
};
struct ServiceStats {
    std::uint32_t phases{}; // Zero for static routing or on-demand search.
    std::uint32_t stops{};  // Number of lines in a condensed search, else 0.
    std::uint64_t builds{},hits{},evictions{},searches{},label_bytes{};
};
struct QueuePosition {
    LinkId link;
    std::size_t ahead;          // Earlier groups on this same edge.
    std::uint64_t units_ahead;
    std::optional<Tick> next;   // Next service tick, whether or not we fit.
    std::optional<Tick> entry;  // If the current queue and supply stay fixed.
    bool operator==(const QueuePosition&) const = default;
};
struct TransitState {
    Tick now;
    std::uint32_t nodes;
    std::vector<Link> links;
    std::vector<Journey> journeys; // Canonical id order on export.
    Timetable timetable{};
    bool operator==(const TransitState&) const = default;
};
struct Traffic {
    std::size_t pending{}, queued{}, moving{}, blocked{};
    std::size_t total() const noexcept { return pending + queued + moving + blocked; }
};

// Call change and submit at the start of a tick, then step. A closed link
// cannot admit new journeys. Existing occupants finish their original transit.
// Records at disconnected nodes wait until a reopening or access expansion.
class Transit {
public:
    Transit(std::uint32_t nodes, std::vector<Link> links, std::uint32_t cache_limit = 32);
    ~Transit();
    Transit(Transit&&) noexcept;
    Transit& operator=(Transit&&) noexcept;
    Transit(const Transit&) = delete;
    Transit& operator=(const Transit&) = delete;
    // Optional sizing hint for active journeys and hot per-step buffers.
    // It is not an admission limit and is not serialized. May invalidate
    // borrowed pointers. Retained across successful restore on this object.
    void reserve_capacity(std::size_t active);
    // A routing choice for equal (node, destination, access, units) in
    // the same decision phase is identical. Share only that query.
    // Every individual admission still competes with the entire queue.
    void prefer_shared_decisions(bool enable) noexcept;
    // Reuse a matching direction table within one packed decision phase.
    // Other profiles, missing rows, timetables and edits keep the general
    // solver. This hint is never persisted as part of travel state.
    void prefer_batched_directions(bool enabled) noexcept;
    [[nodiscard]] std::uint64_t batched_directions() const noexcept;
    [[nodiscard]] std::uint64_t shared_decisions() const noexcept;
    // Waiting time, priority and hop count stay individual. Every
    // journey counts against capacity and emits its own events. A limited
    // decision budget or a timetable can force individual processing.
    enum class MovePacking {
        disabled,    // The default, one entry per trip.
        departures,  // Adjacent equivalent first hops.
        converge,    // Index recently admitted heads, attach single trips.
        combine      // Also attach short groups after paths meet.
    };
    void prefer_packed_moves(MovePacking mode);
    [[nodiscard]] std::uint64_t packed_moves() const noexcept;
    // An optional ordered prefix for contested lanes with many arrivals
    // in increasing readiness order. Rechecks new ranks before each take.
    void prefer_ordered_queues(bool enable) noexcept;
    [[nodiscard]] std::uint64_t ordered_releases() const noexcept;
    [[nodiscard]] Tick now() const noexcept;
    // Next possible internal change, assuming a positive decision budget.
    // Pending requests wake immediately, moving trips on exit, queued trips
    // on the next departure. Blocked trips need an external edit. UINT64_MAX
    // means no autonomous work. Also consider the host's own input deadlines.
    [[nodiscard]] Tick next_action() const noexcept;
    // Skip exactly the idle interval [now,at). Never crosses an internal
    // action. Rejects backward or unrepresentable times without mutation.
    // Call before submitting a request or editing at a future logical tick.
    // A forward skip expires the previous step's borrowed arrival span.
    [[nodiscard]] bool skip_to(Tick at) noexcept;
    [[nodiscard]] const Routes& network() const noexcept;
    [[nodiscard]] bool prepare_routes(std::uint32_t access = UINT32_MAX,
                                      std::span<const LinkId> frequent = {});
    [[nodiscard]] bool prepare_profiles(std::span<const RouteProfile> profiles,
                                        std::span<const LinkId> frequent = {});
    // See Routes::prepare_hubs. This is an optional cache, never save data.
    [[nodiscard]] bool prepare_hubs(std::uint64_t max_bytes=64ull<<20);
    // Static routing on connected regions. Rebuild after restore.
    [[nodiscard]] bool prepare_regions(std::span<const NodeId> sizes,
        std::span<const RouteProfile> profiles,RegionOptions options={},Executor* workers=nullptr);
    // Immutable tables accelerate fixed-cost routing only. On restore
    // compatible tables are retained and eligibility is rechecked.
    [[nodiscard]] bool set_directions(std::span<const DirectionTable> tables);
    // Pure trip-state query. May populate this graph's private route cache.
    // Use to warm selected destinations before a network exchange.
    [[nodiscard]] Hop route(NodeId from,NodeId to,RouteProfile profile={});
    // Replace all periodic gates. Existing queues keep their edge and age.
    // Already admitted journeys keep their exit tick. No other state changes.
    // The default, empty timetable restores static, always-on service.
    void set_timetable(Timetable table);
    [[nodiscard]] const Timetable& timetable() const noexcept;
    [[nodiscard]] ServiceStats service_stats() const noexcept;
    // Uses the same policy as new decisions at the supplied absolute time.
    // With earliest routing, cost is elapsed physical time without queues.
    // Ties minimize time on ordinary links before the first service or the
    // destination, then the first link id. route() is the static baseline.
    [[nodiscard]] Hop plan(NodeId from,NodeId to,Tick start,RouteProfile profile={});
    // No forecast past the Tick range. Closed edges have no departures.
    [[nodiscard]] std::optional<Tick> next_departure(LinkId link,Tick from) const;
    // Only queued trips have a position. A projection excludes pending/new
    // requests and network changes. It neither books a slot nor reorders it.
    [[nodiscard]] std::optional<QueuePosition> queue_position(TripId id) const;
    [[nodiscard]] Traffic counts() const noexcept;
    // Strict priority/FIFO order. If the next journey cannot fit in the
    // residual capacity, subsequent journeys must also wait for the next tick.
    [[nodiscard]] std::size_t queue_size(LinkId id) const;
    [[nodiscard]] std::uint64_t queue_load(LinkId id) const;
    // Pointer is invalidated by mutations. Ids may be reused after delivery.
    [[nodiscard]] const Journey* find(TripId id) const noexcept;
    [[nodiscard]] bool submit(Request request);
    void change(LinkId id, Passage passage);
    // An idle tick-zero replacement with the SAME node count and ordered
    // endpoints. Equivalent to one change per link in id order followed by
    // set_timetable. Only invalidated queues replan. Existing occupants
    // keep their scheduled exits. Swaps warmed routing caches, no new
    // searches. Does not swap trip records or the current clock. Rejects
    // incompatible topology without changing either object. On success all
    // borrowed references into both routing configurations expire.
    [[nodiscard]] bool exchange_passages(Transit& prepared);
    // Exchange graphs and prepared caches with an idle tick-zero Transit.
    // The caller supplies stable node ids. New nodes may be appended.
    // continuation maps old edges to new ones with identical endpoints.
    // An omitted map implies unchanged ids for all occupied edges. A removed
    // occupied edge needs a closed replacement to carry its original exits.
    // Pending, waiting and blocked trips replan at the next decision phase,
    // keeping their queue age. On rejection both instances are unchanged.
    // On success any borrowed spans/pointers into either instance expire.
    [[nodiscard]] bool exchange_network(Transit& prepared,
                                        std::span<const LinkId> continuation={});
    // Limit is the number of pending first-hop decisions, not wall time
    // or cache misses. Arrival span is valid until the next step or restore.
    // A successful network exchange also expires the arrival span.
    // An optional caller buffer is overwritten with only this tick's actual
    // admissions, in ascending trip id order. No records for plans or queues.
    // With a nonempty filter supply one byte per current link and a buffer.
    // Only admissions on nonzero links are recorded. Routing is unaffected.
    [[nodiscard]] std::span<const Arrival> step(std::uint32_t decision_limit = UINT32_MAX,
                                              std::vector<Admission>* admissions = nullptr,
                                              std::span<const std::uint8_t> filter = {});
    // Capture copies the active journeys and timetable, sharing the
    // current links until the first graph edit. Materialization and
    // canonical ordering can run later without accessing the live graph.
    class Frozen {
        friend class Transit;
        TransitState data_{};
        std::optional<CowBlock<std::vector<Link>>> links_;
    public:
        [[nodiscard]] TransitState snapshot() const &;
        [[nodiscard]] TransitState snapshot() &&;
    };
    [[nodiscard]] Frozen freeze() const;
    // Recycle capacity only after all readers of the old image have finished.
    // A failed allocation may leave destination incomplete, never the source.
    void freeze_into(Frozen& destination) const;
    // Extract active trips in ascending id order without copying the graph.
    // Reuses the caller's storage, independently of the lifetime of this sim.
    void copy_journeys(std::vector<Journey>& out) const;
    // Same canonical order, without copying full journey records. Like
    // find(), references expire at the next mutation or destruction.
    // Convert to owned presentation data before crossing a thread boundary.
    void journey_refs(std::vector<const Journey*>& out) const;
    [[nodiscard]] TransitState snapshot() const;
    [[nodiscard]] bool restore(TransitState state);

private:
    friend class RoadNetwork;
    // Called only with a validated passage or an idle prefix extension.
    // A dependency cone is computed by the road owner before this barrier.
    std::size_t revise(LinkId id,Passage passage,Transit* extension,
                       std::span<const std::uint8_t> affected);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
