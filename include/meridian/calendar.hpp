#pragma once

#include <meridian/event_order.hpp>
#include <meridian/time.hpp>
#include <map>
#include <span>
#include <vector>

namespace meridian {

struct CalendarStorage {
    std::size_t slots{}, spare{}, sorting{}; // Reserved payload bytes only.
    [[nodiscard]] std::size_t bytes() const noexcept { return slots+spare+sorting; }
};

// A single-writer time wheel with sparse overflow by deadline. Merge worker
// output here at a barrier. Tick UINT64_MAX is reserved for end-of-time.
class Calendar {
public:
    explicit Calendar(Tick at = 0, std::uint32_t horizon = 1024);
    [[nodiscard]] Tick now() const noexcept { return now_; }
    [[nodiscard]] std::size_t size() const noexcept { return count_; }

    // Accept unsorted batches. No past events. Duplicate keys are errors at
    // dispatch, even if they originated from different producers.
    [[nodiscard]] bool push(std::span<const Event> batch);
    [[nodiscard]] bool push(Event event) { return push({&event, 1}); }
    // Consume a batch for ONE deadline. On success the argument is empty
    // and borrowed addresses must be relinquished. An empty destination
    // slot takes ownership of the payload without copying. On validation
    // failure neither the batch nor the queue changes.
    [[nodiscard]] bool push_owned(std::vector<Event>& batch);
    // Removes all records with a given key. Payload does not participate.
    std::size_t cancel(const Event& key);

    // On success, swaps out the ordered bucket and advances one tick.
    // On duplicate, output is empty, time and pending records are unchanged.
    // Repair via cancel before retrying. Throws at end-of-time.
    // An optional executor is only used for sufficiently large buckets.
    [[nodiscard]] bool pop(std::vector<Event>& output,Executor* workers=nullptr);
    [[nodiscard]] SortStats last_sort() const noexcept { return sorter_.stats(); }
    [[nodiscard]] CalendarStorage storage() const noexcept;
    // Drop idle allocations at a host-chosen boundary. Live buckets remain.
    void release_idle() noexcept;
    [[nodiscard]] Tick next_deadline() const noexcept;
    [[nodiscard]] bool skip_to(Tick at);
    [[nodiscard]] std::vector<Event> snapshot() const;
    [[nodiscard]] bool restore(Tick at, std::span<const Event> events);
private:
    using Bucket = std::vector<Event>;
    Bucket& bucket(Tick tick);
    void recycle(Bucket& empty) noexcept;
    void promote();
    Tick now_;
    std::size_t count_ = 0;
    std::vector<Bucket> wheel_;
    std::map<Tick, Bucket> overflow_;
    Bucket spare_;
    EventSorter sorter_;
};

} // namespace meridian
