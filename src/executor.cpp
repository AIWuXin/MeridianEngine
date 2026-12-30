#include <meridian/executor.hpp>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace meridian {

struct Executor::Impl {
    explicit Impl(std::uint32_t n) {
        if (n == 0 || n > 256) throw std::invalid_argument("lanes outside [1,256]");
        workers.reserve(n - 1);
        try {
            for (std::uint32_t i = 1; i < n; ++i) {
                workers.emplace_back([this] {
                    std::uint64_t seen = 0;
                    std::unique_lock lock(gate);
                    while (true) {
                        ready.wait(lock, [this, seen] { return stopping || epoch != seen; });
                        if (stopping) return;
                        seen = epoch;
                        // A late wake can observe an already retired phase.
                        // Acquire actual work before joining this barrier.
                        if (!accepting) continue;
                        const auto first = take();
                        if (first >= blocks) continue;
                        ++outstanding;
                        lock.unlock();
                        execute(first);
                        lock.lock();
                        if (--outstanding == 0) finished.notify_one();
                    }
                });
            }
        } catch (...) {
            shutdown();
            throw;
        }
    }
    ~Impl() { shutdown(); }

    void shutdown() {
        {
            std::lock_guard lock(gate);
            stopping = true;
        }
        ready.notify_all();
        for (auto& worker : workers) worker.join();
    }

    std::uint64_t take() noexcept { return next.fetch_add(1, std::memory_order_relaxed); }

    void execute(std::uint64_t initial) {
        for (auto index = initial; index < blocks; index = take()) {
            const auto first = index * grain;
            const Range range{static_cast<std::uint32_t>(first),
                static_cast<std::uint32_t>(std::min<std::uint64_t>(first + grain, count))};
            try {
                (*task)(static_cast<std::uint32_t>(index), range);
            } catch (...) {
                std::lock_guard lock(gate);
                if (index < first_error) {
                    first_error = index;
                    error = std::current_exception();
                }
            }
        }
    }

    std::vector<std::thread> workers;
    std::condition_variable ready, finished;
    std::mutex gate;
    std::atomic_flag busy = ATOMIC_FLAG_INIT;
    std::atomic<std::uint64_t> next{};
    std::uint64_t epoch{}, first_error{}, blocks{};
    std::size_t outstanding{};
    std::uint32_t count{}, grain{};
    bool stopping{}, accepting{}; // protected by gate
    const Task* task{};
    std::exception_ptr error;
};

Executor::Executor(std::uint32_t n) : impl_(std::make_unique<Impl>(n)) {}
Executor::~Executor() = default;
std::uint32_t Executor::lanes() const noexcept {
    return static_cast<std::uint32_t>(1 + impl_->workers.size());
}
void Executor::run(std::uint32_t count, std::uint32_t grain, const Task& task) {
    if (!grain || !task) throw std::invalid_argument("invalid phase");
    auto& p = *impl_;
    if (p.busy.test_and_set()) throw std::logic_error("executor is busy");
    struct Release {
        std::atomic_flag& flag;
        ~Release() { flag.clear(); }
    } release{p.busy};

    if (!count) return;
    if (count <= grain) {
        task(0, {0, count});
        return;
    }
    p.next.store(0, std::memory_order_relaxed);
    p.count = count;
    p.grain = grain;
    p.blocks = 1 + (count - 1) / grain;
    p.error = nullptr;
    p.first_error = UINT64_MAX;
    p.task = &task;
    if (!p.workers.empty()) {
        {
            std::lock_guard lock(p.gate);
            p.accepting = true;
            ++p.epoch;
        }
        p.ready.notify_all();
    }
    p.execute(p.take());
    if (!p.workers.empty()) {
        std::unique_lock lock(p.gate);
        // At this point all blocks have an owner. Retire the epoch for
        // sleepers, then wait only for workers actually holding a block.
        // accepting remains false until the next task is fully published.
        p.accepting = false;
        p.finished.wait(lock, [&p] { return p.outstanding == 0; });
    }
    p.task = nullptr;
    if (p.error) std::rethrow_exception(p.error);
}
} // namespace meridian
