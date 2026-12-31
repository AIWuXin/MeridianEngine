#pragma once

#include <meridian/time.hpp>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace meridian {

// One coarse background computation. A worker may prepare private data
// immediately and optionally take one credit per deterministic work slice.
// Blocking in acquire() only affects the worker. A cancellation wakes it.
class WorkPermit {
public:
    WorkPermit(const WorkPermit&)=delete;
    WorkPermit& operator=(const WorkPermit&)=delete;
    [[nodiscard]] bool cancelled() const noexcept {
        return cancelled_.load(std::memory_order_relaxed);
    }
    [[nodiscard]] bool acquire() {
        std::unique_lock guard(mutex_);
        wake_.wait(guard,[&]{return cancelled() || drain_ || used_<granted_;});
        if (cancelled()) return false;
        if (used_<granted_) ++used_;
        return true;
    }
private:
    template<class> friend class ScheduledTask;
    explicit WorkPermit(Tick start):used_(start),granted_(start) {}
    void grant(Tick end,bool drain) {
        {
            std::lock_guard guard(mutex_);
            granted_=end;
            drain_=drain;
        }
        wake_.notify_one();
    }
    void cancel() {
        {
            std::lock_guard guard(mutex_);
            cancelled_.store(true,std::memory_order_relaxed);
        }
        wake_.notify_one();
    }
    std::mutex mutex_;
    std::condition_variable wake_;
    std::atomic<bool> cancelled_{false};
    Tick used_,granted_;
    bool drain_=false;
};

// A single-owner deterministic publication boundary for work from immutable
// inputs. The result (or exception) is made available EXACTLY at due. At
// that time outstanding credit limits are lifted and the owner waits for
// completion. Never use ready() to decide when the world changes.
//
// Capture input snapshots by value. The worker may not call back into its
// owner, wait for a later simulation tick or keep the permit after return.
// Stopping is cooperative. Cancel and destruction join the worker.
template<class T>
class ScheduledTask {
    static_assert(std::is_object_v<T> && std::is_move_constructible_v<T>);
public:
    template<class F>
    ScheduledTask(Tick begin,Tick due,F&& work):now_(begin),due_(due),permit_(begin) {
        if (begin>=due) throw std::invalid_argument("invalid scheduled task window");
        worker_=std::async(std::launch::async,
            [this,fn=std::make_unique<std::decay_t<F>>(std::forward<F>(work))]() mutable {
                // Drop input captures on the worker even on cancellation
                // or when invocation throws. The owner only takes T.
                auto local=std::move(fn);
                result_.emplace(std::invoke(*local,permit_));
            });
    }
    ScheduledTask(const ScheduledTask&)=delete;
    ScheduledTask& operator=(const ScheduledTask&)=delete;
    ~ScheduledTask() { cancel(); }
    [[nodiscard]] Tick now() const noexcept { return now_; }
    [[nodiscard]] Tick due() const noexcept { return due_; }
    [[nodiscard]] bool pending() const noexcept { return worker_.valid(); }
    [[nodiscard]] bool ready() const {
        return pending() && worker_.wait_for(std::chrono::seconds(0))==std::future_status::ready;
    }
    // Account for [now(), end). Each tick grants one permit. Repeated
    // observations of the same tick have no effect; do not skip past due.
    [[nodiscard]] std::optional<T> advance(Tick end) {
        grant(end);
        return collect();
    }
    // Keep the owner's presentation loop responsive at due without
    // publishing any part of the result. Only read previously committed
    // display snapshots from on_wait. Never advance this task from there.
    // The timeout is wall time, not simulation credit. The caller still
    // waits for all work. If on_wait throws, advance(due()) can be retried.
    template<class F>
    [[nodiscard]] std::optional<T> advance_wait(Tick end,std::chrono::milliseconds interval,F&& on_wait) {
        if (interval.count()<=0) throw std::invalid_argument("invalid wait interval");
        grant(end);
        if (end==due_) {
            struct Scope {
                bool& active;
                ~Scope() {active=false;}
            } guard{waiting_};
            waiting_=true;
            while (worker_.wait_for(interval)==std::future_status::timeout) {
                std::invoke(on_wait);
                if (!pending()) throw std::logic_error("scheduled task cancelled while waiting");
            }
        }
        return collect();
    }
    void cancel() noexcept {
        if (!pending()) return;
        permit_.cancel();
        worker_.wait();
        worker_=std::future<void>{};
        result_.reset();
    }
private:
    void grant(Tick end) {
        if (waiting_ || !pending()) throw std::logic_error("inactive or reentered scheduled task");
        if (end<now_ || end>due_) throw std::out_of_range("scheduled task boundary");
        if (end!=now_) {
            permit_.grant(end,end==due_);
            now_=end;
        }
    }
    std::optional<T> collect() {
        if (now_!=due_) return std::nullopt;
        worker_.get();
        return std::move(result_);
    }
    bool waiting_=false;
    Tick now_,due_;
    WorkPermit permit_;
    // Keep T out of future storage. Some older standard libraries require
    // default construction there, even for move-only return values.
    std::optional<T> result_;
    std::future<void> worker_;
};
} // namespace meridian
