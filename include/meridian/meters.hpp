#pragma once

#include <meridian/archive.hpp>
#include <meridian/time.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace meridian {

using MeterId=std::uint32_t;
// Signed constant rate applied to an unsigned quantity. At the target
// the meter stops. A stopped meter has rate 0 and target == value.
// The application chooses the unit (e.g. integer subunits for fractions).
struct Meter {
    std::uint64_t value{},target{};
    std::int64_t rate{};
    bool operator==(const Meter&) const = default;
};
struct MeterEdit {
    MeterId id;
    Meter before,after; // Compared at the current logical time.
    bool operator==(const MeterEdit&) const = default;
};
struct MeterHit {
    MeterId id;
    std::int64_t rate; // Rate before stopping.
    std::uint64_t target,unused; // Unapplied magnitude on the final tick.
    bool operator==(const MeterHit&) const = default;
};
enum class MeterLayout : std::uint8_t { id, deadline };
// Logical page payload and reserved vector backing storage. Omits map
// nodes, page directory, allocator overhead and other frozen versions.
struct MeterStorage {
    std::uint64_t row_bytes{},position_bytes{},bucket_bytes{},scratch_bytes{};
    std::uint32_t deadlines{};
    std::uint64_t layout_bytes{}; // Shared, immutable id -> physical slot map.
    [[nodiscard]] std::uint64_t reserved_bytes() const noexcept {
        return row_bytes+position_bytes+bucket_bytes+scratch_bytes+layout_bytes;
    }
};
struct MeterState {
    Tick now{};
    std::vector<Meter> rows;
    bool operator==(const MeterState&) const = default;
    // Validate and write the same canonical rows as Meters::write, without
    // allocating a temporary scheduler. Reject invalid values before begin.
    void write(ArchiveWriter& writer,std::uint32_t tag) const;
};

// Exact integration of independent, piecewise linear quantities. No scans
// of dormant subjects or ticks between deadlines. Single writer. Meter ids
// are stable dense slots; the owner maps them to its persistent handles.
class Meters {
public:
    explicit Meters(std::span<const Meter> initial={},Tick at=0);
    ~Meters();
    Meters(Meters&&) noexcept;
    Meters& operator=(Meters&&) noexcept;
    Meters(const Meters&)=delete;
    Meters& operator=(const Meters&)=delete;

    [[nodiscard]] Tick now() const noexcept;
    [[nodiscard]] std::uint32_t size() const noexcept;
    [[nodiscard]] std::uint32_t active() const noexcept;
    [[nodiscard]] std::optional<Tick> next() const noexcept;
    [[nodiscard]] std::optional<Tick> due(MeterId id) const;
    [[nodiscard]] Meter at(MeterId id) const;
    // Advances [now,end) before any edits at end. Cannot skip a hit.
    // Hits are sorted by id; the span expires on advance, restore or commit.
    [[nodiscard]] std::span<const MeterHit> advance(Tick end);
    // Each id can appear only once. Stale values, invalid directions, bad
    // ids or unrepresentable deadlines reject the entire batch.
    [[nodiscard]] bool apply(std::span<const MeterEdit> changes);
    void grow(std::uint32_t extent); // Append stopped zero meters.
    // One-time physical ordering for recurring workloads. Schedule at a
    // quiet boundary: O(size) time and up to a second table of temporary
    // storage. Later growth appends in id order. Ids, pending hits, eligible
    // branches and serialized bytes are unchanged. Reading a save uses id
    // order. Full scans by id may cost more when packed by deadline.
    // For deadline order, window is a power of two from 128 to 65536.
    // Each aligned id range of that size is reordered independently.
    // Smaller windows improve scan locality but can detach more pages.
    void repack(MeterLayout layout,std::uint32_t window=32768);
    // storage() visits deadline buckets, not the individual rows.
    [[nodiscard]] MeterStorage storage() const noexcept;
    // Reclaim temporary capacities at a quiet boundary. All logical values
    // and the latest hits are retained, but borrowed hit spans expire.
    void release_idle();

    class Frozen {
        friend class Meters;
        struct Data;
        std::shared_ptr<const Data> data_;
        explicit Frozen(std::shared_ptr<const Data> data);
    public:
        [[nodiscard]] MeterState snapshot() const;
        // Shares value pages and reconstructs the private deadline index.
        // Can run on a worker, using no reference to the ongoing writer.
        [[nodiscard]] Meters branch() const;
        void write(ArchiveWriter& writer,std::uint32_t tag) const;
    };
    [[nodiscard]] Frozen freeze() const;
    // Publish a branch at the live table's exact next hit. The original
    // table must have had no intervening edits, growth, restore or hits.
    // The branch may edit only after processing that hit. Other simulation
    // inputs must be validated by the host. Failure changes neither table.
    // Success exchanges ownership: the caller takes back the old table.
    [[nodiscard]] bool commit(Meters& candidate,Tick end) noexcept;
    [[nodiscard]] std::span<const MeterHit> hits() const noexcept;
    [[nodiscard]] std::uint64_t detached_bytes(const Frozen& base) const noexcept;
    [[nodiscard]] MeterState snapshot() const;
    [[nodiscard]] bool restore(const MeterState& state);
    void write(ArchiveWriter& writer,std::uint32_t tag) const;
    [[nodiscard]] static Meters read(ArchiveReader& reader,std::uint32_t tag,
                                     std::uint32_t max_rows);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
