#pragma once

#include <meridian/time.hpp>
#include <functional>
#include <memory>

namespace meridian {
namespace detail { struct RuntimeState; }

// Synchronous phase barrier. A callback may run concurrently on disjoint
// ranges. Read only the previous snapshot and write by block index, never
// by thread index. One dispatcher per executor. Reentrancy is rejected.
class Executor {
public:
    explicit Executor(std::uint32_t lanes = 1); // Includes the caller.
    // Optional thread-local setup, once on each new worker, never on the
    // caller. Indices 1..lanes-1 identify threads only during startup.
    // Setup may run concurrently. It must not block on another worker.
    // An exception joins every created worker and fails construction.
    using WorkerSetup=std::function<void(std::uint32_t)>;
    Executor(std::uint32_t lanes,const WorkerSetup& setup);
    ~Executor();
    Executor(const Executor&) = delete;
    Executor& operator=(const Executor&) = delete;
    [[nodiscard]] std::uint32_t lanes() const noexcept;

    using Task = std::function<void(std::uint32_t, Range)>;
    // Even on failure all blocks finish. Rethrows the exception from the
    // lowest failing block on the caller. The caller discards staged writes.
    void run(std::uint32_t count, std::uint32_t grain, const Task& task);

private:
    // Runtime-only. One caller can still run synchronous phases with
    // unoccupied lanes while isolated system callbacks are in flight.
    friend struct detail::RuntimeState;
    void alongside(std::uint32_t count,const Task& isolated,const std::function<void()>& chain);
    // The owner of a disjoint partition can offer the rest of its
    // lanes after its entire interval has completed.
    [[nodiscard]] bool available() const;
    [[nodiscard]] bool assist();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
