#pragma once

#include <chrono>
#include <memory>

namespace meridian {

// Per-thread wall-clock helper for presentation and external scheduling.
// A late wake never changes the number or order of simulation ticks.
// No process-wide or system-wide clock period changes are made.
class DeadlineWait {
public:
    using Clock = std::chrono::steady_clock;
    DeadlineWait();
    ~DeadlineWait();
    DeadlineWait(const DeadlineWait&) = delete;
    DeadlineWait& operator=(const DeadlineWait&) = delete;
    bool high_resolution() const noexcept;
    void until(Clock::time_point target);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
