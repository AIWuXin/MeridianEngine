#include <meridian/executor.hpp>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace meridian {
namespace {
// Only an owning runtime strand may start phases during alongside().
// Withdraw this ticket for the entire phase, including callbacks that
// happen to run on the owner. Recursion remains invalid.
thread_local const Executor* dispatcher=nullptr;
}

struct Executor::Impl {
    explicit Impl(std::uint32_t n,const WorkerSetup& setup) {
        if (n == 0 || n > 256) throw std::invalid_argument("lanes outside [1,256]");
        workers.reserve(n - 1);
        std::uint32_t started=0,failed=n;
        std::exception_ptr startup_error;
        try {
            for (std::uint32_t i = 1; i < n; ++i) {
                workers.emplace_back([this,lane=i,n,&setup,initialize=bool(setup),&started,&failed,&startup_error] {
                    std::exception_ptr issue;
                    if (initialize) {
                        try {setup(lane);}
                        catch (...) {issue=std::current_exception();}
                    }
                    std::uint64_t seen = 0;
                    std::unique_lock lock(gate);
                    if (initialize) {
                        if (issue && lane<failed) {failed=lane;startup_error=std::move(issue);}
                        if (++started==n-1) finished.notify_one();
                    }
                    while (true) {
                        ready.wait(lock, [this, seen] { return stopping || epoch != seen || issued<jobs; });
                        if (stopping) return;
                        if (issued<jobs) {
                            const auto i=issued++;
                            lock.unlock();
                            std::exception_ptr failure;
                            try {(*auxiliary)(i,{i,i+1});}
                            catch (...) {failure=std::current_exception();}
                            lock.lock();
                            if (failure && i<aux_index) {
                                aux_index=i;
                                aux_error=std::move(failure);
                            }
                            if (!--remaining) finished.notify_one();
                            // A synchronous epoch may already have ended.
                            // Re-read both the epoch and accepting under gate.
                            continue;
                        }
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
            if (setup) {
                std::unique_lock lock(gate);
                finished.wait(lock,[&]{return started==n-1;});
                if (startup_error) std::rethrow_exception(startup_error);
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
    // Auxiliary jobs have a separate lifetime from each phase's task.
    // All four counters and both task pointers are published under gate.
    std::uint32_t jobs{},issued{},remaining{},aux_index{};
    const Task* auxiliary{};
    std::exception_ptr aux_error;
};

Executor::Executor(std::uint32_t n) : Executor(n,{}) {}
Executor::Executor(std::uint32_t n,const WorkerSetup& setup) : impl_(std::make_unique<Impl>(n,setup)) {}
Executor::~Executor() = default;
std::uint32_t Executor::lanes() const noexcept {
    return static_cast<std::uint32_t>(1 + impl_->workers.size());
}
bool Executor::available() const {
    auto& p=*impl_;
    std::lock_guard lock(p.gate);
    return p.accepting && p.next.load(std::memory_order_relaxed)<p.blocks;
}
bool Executor::assist() {
    auto& p=*impl_;
    std::unique_lock lock(p.gate);
    if (!p.accepting || p.next.load(std::memory_order_relaxed)>=p.blocks) return false;
    const auto index=p.take();
    if (index>=p.blocks) return false;
    // Exactly the same registration barrier as a resident worker.
    // Nothing can replace the phase or destroy its callback until the
    // destination dispatcher observes all arrivals at the barrier.
    ++p.outstanding;
    lock.unlock();
    p.execute(index);
    lock.lock();
    if (!--p.outstanding) p.finished.notify_one();
    return true;
}
void Executor::alongside(std::uint32_t count,const Task& isolated,const std::function<void()>& chain) {
    auto& p=*impl_;
    if (!count || p.workers.empty() || !isolated || !chain)
        throw std::invalid_argument("invalid parallel strands");
    if (p.busy.test_and_set()) throw std::logic_error("executor is busy");
    struct Leave {
        Impl& p;
        const Executor* previous=dispatcher;
        ~Leave() {dispatcher=previous;p.busy.clear();}
    } leave{p};
    {
        std::lock_guard lock(p.gate);
        p.issued=0;
        p.aux_index=p.jobs=p.remaining=count;
        p.aux_error=nullptr;
        p.auxiliary=&isolated;
    }
    p.ready.notify_all();
    dispatcher=this;
    std::exception_ptr failure;
    try {chain();} catch (...) {failure=std::current_exception();}
    {
        std::unique_lock lock(p.gate);
        p.finished.wait(lock,[&]{return !p.remaining;});
        p.auxiliary=nullptr;
        if (p.aux_error) failure=std::move(p.aux_error);
    }
    if (failure) std::rethrow_exception(failure);
}
void Executor::run(std::uint32_t count, std::uint32_t grain, const Task& task) {
    if (!grain || !task) throw std::invalid_argument("invalid phase");
    auto& p = *impl_;
    const bool nested=p.busy.test_and_set();
    if (nested && dispatcher!=this) throw std::logic_error("executor is busy");
    struct Release {
        std::atomic_flag& flag;
        bool nested;
        const Executor* previous;
        ~Release() {
            dispatcher=previous;
            if (!nested) flag.clear();
        }
    } release{p.busy,nested,std::exchange(dispatcher,nullptr)};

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
