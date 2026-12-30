#pragma once
#include <meridian/access.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace meridian::planet {

// A dense, reusable slot in one local flow. The host maps slots to persistent
// handles and decides when a completed slot may be used for another request.
using VisitId=std::uint32_t;
enum class VisitStage : std::uint8_t { pending, queued, moving };
struct Visit {
    VisitId id=UINT32_MAX;
    CellIndex cell=no_cell, to=no_cell;
    VisitStage stage=VisitStage::pending;
    std::uint64_t start{}, ready{};         // Ready at the current cell.
    std::uint64_t entered{}, due{};          // Only valid while moving.
    std::uint64_t waited{};                  // Settled on departure/service.
    bool operator==(const Visit&) const=default;
};
struct Served {
    VisitId id;
    CellIndex terminal;
    std::uint64_t start, finish, waited;
    bool operator==(const Served&) const=default;
};
struct AccessTraffic {
    std::uint32_t pending{}, queued{}, moving{};
    std::uint32_t stalled{}; // Subset of queued with no path or zero quota.
    [[nodiscard]] std::uint32_t total() const noexcept {return pending+queued+moving;}
    bool operator==(const AccessTraffic&) const=default;
};
struct FlowEdit {
    TravelEdit travel;
    std::uint32_t before_quota,after_quota;
};
struct AccessFlowState {
    Lattice grid;
    std::uint32_t slots;
    std::uint64_t now;
    std::vector<TravelCell> cells;
    std::vector<std::uint32_t> quota;
    std::vector<Visit> visits; // Sparse, in ascending id order.
};

// Detached costs and quotas. No queue data or callbacks into a live flow.
// Single owner, movable to a worker. After a successful publication this
// object retains the retired field and can prepare the next batch without
// another full build. Destruction never waits for a thread.
class FlowPreparation {
public:
    ~FlowPreparation();
    FlowPreparation(FlowPreparation&&) noexcept;
    FlowPreparation& operator=(FlowPreparation&&) noexcept;
    FlowPreparation(const FlowPreparation&)=delete;
    FlowPreparation& operator=(const FlowPreparation&)=delete;
    // Optional. Build the first field, or catch a retired field up to its
    // last publication. prepare() also does this on demand.
    void warm();
    [[nodiscard]] bool prepare(std::span<const FlowEdit> edits);
    [[nodiscard]] bool prepared() const noexcept;
    [[nodiscard]] std::uint64_t storage_bytes() const noexcept;
private:
    friend class AccessFlow;
    struct Impl;
    explicit FlowPreparation(std::unique_ptr<Impl> candidate) noexcept;
    std::unique_ptr<Impl> impl_;
};

// Many agents heading for interchangeable terminals on one weighted field.
// No individual destination search. Routes minimize effort, not queueing.
// Each cell has a per-tick departure quota, or a service quota at a terminal.
// Zero quota pauses this cell without changing its attraction. Set effort to
// zero to block it or clear the terminal flag to stop attracting traffic.
//
// Single writer. Submit and edit at the tick boundary, then step. A queue
// orders by (ready, id) and keeps its age when the field changes. A committed
// hop always reaches its original next cell at the agreed time. If that cell
// is now blocked, it holds the visitor until a later edit reopens a path.
class AccessFlow {
public:
    AccessFlow(Lattice grid, std::vector<TravelCell> cells,
               std::vector<std::uint32_t> quota, std::uint32_t slots);
    // Build a standalone candidate in one pass. Same invariant checks as
    // restore(), without requiring an existing grid or an empty flow first.
    // Throws std::invalid_argument if the snapshot is inconsistent.
    explicit AccessFlow(AccessFlowState state);
    ~AccessFlow();
    AccessFlow(AccessFlow&&) noexcept;
    AccessFlow& operator=(AccessFlow&&) noexcept;
    AccessFlow(const AccessFlow&)=delete;
    AccessFlow& operator=(const AccessFlow&)=delete;
    [[nodiscard]] const AccessMap& field() const noexcept;
    [[nodiscard]] std::span<const std::uint32_t> quota() const noexcept;
    [[nodiscard]] std::uint32_t slots() const noexcept;
    [[nodiscard]] std::uint64_t now() const noexcept;
    [[nodiscard]] AccessTraffic counts() const noexcept;
    [[nodiscard]] std::uint32_t queue_size(CellIndex cell) const;
    [[nodiscard]] std::uint64_t storage_bytes() const noexcept;
    // Borrowed until the next mutation. Includes pending submissions.
    [[nodiscard]] const Visit* find(VisitId id) const noexcept;
    // Append unoccupied slots. Shrinking is not supported.
    void grow(std::uint32_t slots);
    [[nodiscard]] bool submit(VisitId id,CellIndex origin);
    // Reject stale, duplicate and out-of-bounds edits without partial changes.
    [[nodiscard]] bool apply(std::span<const FlowEdit> edits);
    // Owner thread. Copies inputs (not visitors or routing labels).
    [[nodiscard]] FlowPreparation fork_field() const;
    // At the agreed logical boundary, after joining the worker. Rejects
    // stale or foreign batches, including every successful apply/restore
    // since capture. Time, slot growth and movement do not invalidate it.
    // Rejected publications change neither object.
    [[nodiscard]] bool publish(FlowPreparation& change) noexcept;
    // UINT64_MAX means no internal action. Consider external commands too.
    [[nodiscard]] std::uint64_t next_action() const noexcept;
    [[nodiscard]] bool skip_to(std::uint64_t at) noexcept; // Skip idle [now,at).
    // Admit arrivals before processing quotas. A visit starting at an open
    // terminal can complete immediately. Output is sorted by id and borrowed
    // until the next step, forward skip, grow or successful restore.
    [[nodiscard]] std::span<const Served> step();
    [[nodiscard]] AccessFlowState snapshot() const;
    // Restore requires the same grid shape and slot limit. Failed validation
    // preserves all live state. Queue links and routing fields are rebuilt.
    [[nodiscard]] bool restore(AccessFlowState state);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian::planet
