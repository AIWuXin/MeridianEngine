#include <meridian/deadline.hpp>
#include <thread>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace meridian {
struct DeadlineWait::Impl {
#if defined(_WIN32) && defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
    HANDLE timer = CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
        TIMER_MODIFY_STATE|SYNCHRONIZE);
    ~Impl() { if (timer) CloseHandle(timer); }
    bool precise() const noexcept { return timer != nullptr; }
    void until(Clock::time_point target) {
        if (!timer) {
            std::this_thread::sleep_until(target);
            return;
        }
        for (;;) {
            const auto delta = target-Clock::now();
            if (delta <= Clock::duration::zero()) break;
            const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(delta).count();
            LARGE_INTEGER due;
            due.QuadPart = -(ns/100+1); // Relative units of 100 ns.
            if (!SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE) ||
                WaitForSingleObject(timer,INFINITE)!=WAIT_OBJECT_0) {
                std::this_thread::sleep_until(target);
                break;
            }
        }
    }
#else
    bool precise() const noexcept { return false; }
    void until(Clock::time_point target) { std::this_thread::sleep_until(target); }
#endif
};
DeadlineWait::DeadlineWait() : impl_(std::make_unique<Impl>()) {}
DeadlineWait::~DeadlineWait() = default;
bool DeadlineWait::high_resolution() const noexcept { return impl_->precise(); }
void DeadlineWait::until(Clock::time_point target) { impl_->until(target); }
} // namespace meridian
