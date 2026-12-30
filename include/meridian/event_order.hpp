#pragma once
#include <cstdint>
#include <span>
#include <array>
#include <vector>

namespace meridian {

// The producer assigns stable keys before merging batches from different workers.
// Payload is a caller-owned index and has no influence on execution order.
struct Event {
    std::uint64_t tick;
    std::uint32_t phase;
    std::uint32_t source;
    std::uint32_t sequence;
    std::uint32_t payload;
    bool operator==(const Event&) const = default;
};

// Sorts in place by (tick, phase, source, sequence), ascending.
// False means duplicate keys. The multiset is retained, possibly reordered.
// Reject the entire batch until the duplicate keys have been resolved.
[[nodiscard]] bool order_events(std::span<Event> events);

class Executor;
struct SortStats {
    std::size_t reordered{},scratch_bytes{};
    std::uint32_t passes{},blocks{};
    bool direct{},partitioned{},windowed{};
};

// Reuse scratch across batches. Large unordered spans use dense, partitioned
// or byte-wise sorting. Workers never race for output offsets. The operation
// is a synchronous barrier; do not nest it in a task of the same executor.
class EventSorter {
public:
    [[nodiscard]] bool order(std::span<Event> events,Executor* workers=nullptr);
    [[nodiscard]] SortStats stats() const noexcept { return stats_; }
private:
    using Histogram=std::array<std::uint32_t,256>;
    struct Probe {
        Event variation{};
        std::uint64_t low{}, high{};
    };
    std::vector<Event> scratch_;
    std::vector<Probe> probes_;
    std::vector<std::uint32_t> dense_;
    std::vector<Histogram> histogram_;
    SortStats stats_;
};
} // namespace meridian
