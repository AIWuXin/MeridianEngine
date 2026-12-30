#pragma once
#include "street_frame.hpp"
#include "street_tables.hpp"
#include <meridian/publication.hpp>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>

namespace lab::city {
enum class StreetJob { none,prepare,seek,compare,step,save,load };
struct StreetStatus {
    StreetJob busy=StreetJob::prepare,last=StreetJob::none;
    U32 processed{},goal{},boundary{};
    U64 revision{};
    bool failed{};
};

// One owner for the entire experiment. The window reads immutable frames.
// Replay operates on the same inputs as the headless benchmark, without
// skipped queues or clock-dependent decisions. Saves use a separate file.
class StreetSession {
    const SiteView view_;
    const std::filesystem::path file_;
    std::atomic<U32> speed_,watch_{UINT32_MAX};
    std::atomic<bool> stop_{};
    Publication<StreetFrame> stream_;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    StreetStatus state_;
    StreetJob pending_=StreetJob::none;
    std::exception_ptr error_;
    std::thread thread_;

    void update(U32 now,U32 goal) {
        std::lock_guard lock(mutex_);
        state_.processed=now;
        state_.goal=goal;
    }
    void complete(StreetJob job,bool failed,U32 tick) {
        std::lock_guard lock(mutex_);
        state_.busy=StreetJob::none;
        state_.last=job;
        state_.failed=failed;
        state_.boundary=tick;
        ++state_.revision;
    }
    void run() try {
        using namespace std::chrono_literals;
        Streets roads(view_,Streets::Width::narrow);
        auto create=[&](bool closure) {
            auto fresh=std::make_unique<StreetDay>(roads,100'000,closure);
            StreetTables::attach(roads,fresh->transit);
            return fresh;
        };
        auto day=create(true);
        StreetCapture capture(*day);
        auto watched=watch_.load();
        FixedClock clock(10);
        auto last=Clock::now();
        auto earning=speed_.load();
        auto publish=[&] {
            return stream_.publish([&](StreetFrame& frame){
                capture.copy(*day,frame,watched);
                frame.phase=clock.due()?1.:clock.interpolation();
                frame.published=last;
                frame.speed=day->complete()?0:earning;
            });
        };
        require(publish(),"first street observation");
        complete(StreetJob::prepare,false,0);
        bool dirty=false;
        for (;;) {
            StreetJob job;
            U32 goal;
            {
                std::lock_guard lock(mutex_);
                job=std::exchange(pending_,StreetJob::none);
                goal=state_.goal;
            }
            if (stop_.load() && job!=StreetJob::save) return;
            if (job!=StreetJob::none) {
                bool failed=false;
                if (job==StreetJob::step) {
                    if (!day->complete()) day->step();
                } else if (job==StreetJob::seek || job==StreetJob::compare) {
                    if (job==StreetJob::compare) goal=day->now();
                    bool closure=day->disruption!=(job==StreetJob::compare);
                    if (job==StreetJob::compare || goal<day->now())
                        day=create(closure);
                    update(day->now(),goal);
                    while (day->now()<goal) {
                        if (stop_.load()) return;
                        day->step();
                        if (!(day->now()%16)) update(day->now(),goal);
                    }
                } else try {
                    if (job==StreetJob::save) {
                        WriteOptions opts{};
                        opts.packing=ArchivePacking::compact;
                        save_atomic(file_,day->info(),[&](ArchiveWriter& w){day->write(w);},opts);
                    } else {
                        ArchiveInput file(file_);
                        ArchiveReader in(file,{64ull<<20,2});
                        require(in.info().schema==StreetDay::schema || in.info().schema==StreetDay::schema+1,
                            "wrong street edition");
                        bool closure=in.info().schema!=StreetDay::schema;
                        if (closure==day->disruption) day->load(in);
                        else {
                            auto replacement=create(closure);
                            replacement->load(in);
                            day.swap(replacement);
                        }
                    }
                } catch (const std::exception&) {failed=true;}
                watched=watch_.load();
                if (!failed && job!=StreetJob::save) clock=FixedClock(10);
                last=Clock::now();
                earning=speed_.load();
                dirty=!publish();
                complete(job,failed,day->now());
                continue;
            }
            auto rate=speed_.load();
            auto now=Clock::now();
            if (earning && !day->complete()) {
                clock.accrue(std::chrono::duration_cast<std::chrono::nanoseconds>(now-last),earning);
                const auto due=std::min<Tick>({8,clock.due(),StreetDay::duration-day->now()});
                for (Tick k=0;k<due;++k) day->step();
                clock.consume(due);
                dirty=dirty || due!=0;
            }
            last=now;
            dirty=dirty || earning!=rate;
            earning=rate;
            const auto focus=watch_.load();
            if (watched!=focus) {watched=focus;dirty=true;}
            if (dirty) dirty=!publish();
            std::unique_lock lock(mutex_);
            auto changed=[&] {return stop_.load() || pending_!=StreetJob::none ||
                watched!=watch_.load() || rate!=speed_.load();};
            if (dirty) wake_.wait_for(lock,1ms,changed);
            else if (!rate || day->complete()) wake_.wait(lock,changed);
            else if (!clock.due()) {
                auto ns=static_cast<std::int64_t>((1.-clock.interpolation())*1.e8/rate);
                wake_.wait_until(lock,last+std::chrono::nanoseconds(ns),changed);
            }
        }
    } catch (...) {
        std::lock_guard lock(mutex_);
        error_=std::current_exception();
    }
public:
    explicit StreetSession(SiteView view,std::filesystem::path file,U32 speed=4)
        :view_(std::move(view)),file_(std::move(file)),speed_(speed),thread_([this]{run();}) {}
    ~StreetSession() {
        {std::lock_guard lock(mutex_);stop_.store(true);}
        wake_.notify_all();
        thread_.join();
    }
    bool request(StreetJob job,U32 boundary=0) {
        if (job==StreetJob::none || job==StreetJob::prepare || boundary>StreetDay::duration) return false;
        {
            std::lock_guard lock(mutex_);
            if (state_.busy!=StreetJob::none || error_) return false;
            pending_=state_.busy=job;
            state_.processed=0;
            state_.goal=boundary;
        }
        wake_.notify_one();
        return true;
    }
    StreetStatus status() const {
        std::lock_guard lock(mutex_);
        if (error_) std::rethrow_exception(error_);
        return state_;
    }
    auto latest() const {return stream_.latest();}
    U32 speed() const noexcept {return speed_.load();}
    void speed(U32 s) {
        {std::lock_guard lock(mutex_);speed_.store(s);}
        wake_.notify_one();
    }
    void watch(U32 id) {
        {std::lock_guard lock(mutex_);watch_.store(id);}
        wake_.notify_one();
    }
};
} // namespace lab::city
