#pragma once
#include <meridian/transit.hpp>

namespace meridian {

// A compact, single-writer solver for many independent local networks.
// Fixed-cost routing, one access profile, unit loads, all decisions at
// every step. These are representational limits, never approximations.
// Stable local ids are in [0, id_count). The host owns the mapping to
// persistent global handles. Use Transit for more general traffic.
//
// snapshot()/restore() use the same TransitState as Transit. They allow
// exact handoff at a tick boundary, even mid-queue or partway along a
// previously edited link. Changing the camera need not change the solver.
class LocalTransit {
public:
    static constexpr std::uint32_t max_nodes=255, max_links=255;
    static constexpr std::uint32_t max_ids=65535, max_priority=65535;
    static constexpr std::uint32_t max_ticks=63; // Single physical link.
    // Work for up to UINT32_MAX successive ticks from an empty clock or
    // oldest restored start. An empty instance renews this automatically.
    // For a longer uninterrupted service, hand off to Transit first.
    LocalTransit(std::uint32_t nodes,std::vector<Link> links,std::uint32_t id_count,
                 Timetable table={},std::uint32_t access=UINT32_MAX);
    ~LocalTransit();
    LocalTransit(LocalTransit&&) noexcept;
    LocalTransit& operator=(LocalTransit&&) noexcept;
    LocalTransit(const LocalTransit&)=delete;
    LocalTransit& operator=(const LocalTransit&)=delete;

    [[nodiscard]] Tick now() const noexcept;
    [[nodiscard]] Tick next_action() const noexcept;
    [[nodiscard]] bool skip_to(Tick tick) noexcept;
    [[nodiscard]] Traffic counts() const noexcept;
    [[nodiscard]] std::size_t queue_size(LinkId id) const;
    [[nodiscard]] std::span<const Link> links() const noexcept;
    [[nodiscard]] bool submit(Request request);
    void change(LinkId id,Passage passage);
    // Optional optimization for queues dominated by ranks 0 and 1. All
    // ranks and ages remain supported. May be changed at a step boundary
    // and persists across restart/restore, like other execution hints.
    void prefer_two_queues(bool enabled) noexcept;
    // Optional one-word active set. Larger networks retain the general
    // queue list, including after restoring a different graph. Returns
    // whether the one-word representation is in use.
    [[nodiscard]] bool prefer_active_mask(bool enabled) noexcept;
    // Gather completed ids from a two-level sparse mask rather than
    // sorting full receipts. Falls back above 4096 possible ids.
    [[nodiscard]] bool prefer_arrival_mask(bool enabled) noexcept;
    // Arrivals and optional admissions in ascending trip-id order.
    // Returned storage is borrowed until advance, restore or destruction.
    std::span<const Arrival> step(std::vector<Admission>* admissions=nullptr);
    // Return values own their storage. No references into the compact arena.
    [[nodiscard]] std::optional<Journey> find(TripId id) const noexcept;
    void copy_journeys(std::vector<Journey>& out) const;
    [[nodiscard]] TransitState snapshot() const;
    // Preserves id_count and access, replaces graph, timetable and trips.
    // Invalid or unsupported input returns false with the old state intact.
    [[nodiscard]] bool restore(const TransitState& state);
    // Reuse an empty arena as a new service with the same ordered endpoints
    // and timetable. Replace every passage, id range, access mask and the
    // clock, invalidating routes and borrowed spans. May rewind time because
    // no journeys survive. Ineligible input leaves the instance untouched.
    [[nodiscard]] bool restart_empty(Tick at,std::span<const Passage> passages,
                                     std::uint32_t id_count,std::uint32_t access=UINT32_MAX);
    // Retained element storage including id slots, queues and work buffers.
    // Excludes object headers, inline fields and allocator overhead.
    [[nodiscard]] std::uint64_t payload_bytes() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
