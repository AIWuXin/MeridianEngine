#pragma once

#include <meridian/time.hpp>
#include <functional>
#include <memory>

namespace meridian {

// Synchronous phase barrier. A callback may run concurrently on disjoint
// ranges. Read only the previous snapshot and write by block index, never
// by thread index. One dispatcher per executor. Reentrancy is rejected.
class Executor {
public:
    explicit Executor(std::uint32_t lanes = 1); // Includes the caller.
    ~Executor();
    Executor(const Executor&) = delete;
    Executor& operator=(const Executor&) = delete;
    [[nodiscard]] std::uint32_t lanes() const noexcept;

    using Task = std::function<void(std::uint32_t, Range)>;
    // Even on failure all blocks finish. Rethrows the exception from the
    // lowest failing block on the caller. The caller discards staged writes.
    void run(std::uint32_t count, std::uint32_t grain, const Task& task);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
