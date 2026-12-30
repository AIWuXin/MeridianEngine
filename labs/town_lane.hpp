#pragma once
#include "settlements.hpp"
#include <exception>
#include <semaphore>
#include <thread>

namespace lab {
// A second synchronous group for the independent town partition. Its
// dispatcher counts as one lane. No Executor is entered by another group.
// There is exactly one simulation owner, and at most one unjoined tick.
class TownLane {
public:
    struct Span {double begin{},end{};};
private:
    Executor workers_;
    std::binary_semaphore ready_{0},done_{0};
    bool stopping_=false,active_=false;
    daily::Settlements* target_{};
    proof::StepLog* log_{};
    const Stopwatch* origin_{};
    Span time_{};
    std::exception_ptr error_;
    std::thread dispatcher_;

    void dispatch() noexcept {
        for (;;) {
            ready_.acquire();
            if (stopping_) return;
            try {
                if (origin_) time_.begin=origin_->ms();
                target_->step(workers_,log_?&log_->wakes:nullptr,log_ && log_->delay);
                if (origin_) time_.end=origin_->ms();
            } catch (...) {
                error_=std::current_exception();
            }
            done_.release();
        }
    }
public:
    explicit TownLane(U32 lanes):workers_(lanes),dispatcher_([this]{dispatch();}) {}
    TownLane(const TownLane&)=delete;
    TownLane& operator=(const TownLane&)=delete;
    ~TownLane() {
        drain();
        stopping_=true;
        ready_.release();
        dispatcher_.join();
    }
    bool active() const noexcept {return active_;}
    void start(daily::Settlements& towns,proof::StepLog* log,const Stopwatch* origin) {
        require(!active_,"town phase in use");
        target_=&towns;
        log_=log;
        origin_=origin;
        time_={};
        error_=nullptr;
        active_=true;
        ready_.release();
    }
    // If the main chain failed, it precedes towns in the established
    // exception order. Always join both before exposing either outcome.
    void drain() noexcept {
        if (!active_) return;
        done_.acquire();
        active_=false;
        target_=nullptr;
        log_=nullptr;
        origin_=nullptr;
    }
    Span finish() {
        require(active_,"missing town phase");
        drain();
        if (error_) std::rethrow_exception(error_);
        return time_;
    }
};
} // namespace lab
