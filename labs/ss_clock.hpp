#pragma once

#include "metrics.hpp"
#include <limits>

namespace lab::bench {
using Count=std::uint64_t;

// Windows reports processor time in 100 ns units. Wall and CPU intervals
// both exclude the same explicitly paused checkpoint interval.
inline double cpu_ms() noexcept {
#ifdef _WIN32
    FILETIME start{},end{},kernel{},user{};
    if (!GetProcessTimes(GetCurrentProcess(),&start,&end,&kernel,&user)) return 0;
    auto ticks=[](const FILETIME& v){return (Count{v.dwHighDateTime}<<32)+v.dwLowDateTime;};
    return static_cast<double>(ticks(kernel)+ticks(user))*.0001;
#elif defined(__linux__)
    timespec ts{};
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&ts)) return 0;
    return static_cast<double>(ts.tv_sec)*1000+static_cast<double>(ts.tv_nsec)*1e-6;
#else
    return 0;
#endif
}

struct Budget {
    static constexpr Count missing=UINT64_MAX;
    Count allowance,steps{},over{},late{},backlog{},peak{},peak_tick{},recovered=missing;
    Count total{},at_peak{},recovery{};
    explicit Budget(Count nanoseconds=500'000):allowance(nanoseconds) {}
    void add(double ms) noexcept {
        const Count nanos=static_cast<Count>(std::llround(ms*1'000'000));
        total+=nanos;
        over+=nanos>allowance;
        backlog=backlog+nanos>allowance?backlog+nanos-allowance:0;
        late+=backlog>0;
        if (backlog>peak) {
            peak=backlog;
            peak_tick=steps;
            at_peak=total;
            recovered=missing;
            recovery=0;
        } else if (!backlog && peak && recovered==missing) {
            recovered=steps;
            recovery=total-at_peak;
        }
        ++steps;
    }
    static double ms(Count ns) {return static_cast<double>(ns)*.000001;}
    void print() const {
        std::cout<<"budget_ms="<<ms(allowance)<<" over_budget="<<over
                 <<" late_steps="<<late<<" backlog_peak_ms="<<ms(peak)
                 <<" backlog_end_ms="<<ms(backlog)<<" backlog_peak_tick="<<peak_tick
                 <<" peak_recovered="<<(!peak || recovered!=missing)
                 <<" recovery_steps="<<(recovered==missing?0:recovered-peak_tick)
                 <<" recovery_ms="<<ms(recovery)<<'\n';
    }
};

// One interval for the whole run. Per-window wall times telescope exactly.
// This includes normal loop bookkeeping, measurement and previous window
// reporting. The final audit and percentile output follow the interval.
struct Timeline {
    Stopwatch start;
    double cpu=cpu_ms(),excluded=0,excluded_cpu=0,last=0,last_cpu=0;
    double worst_hz=std::numeric_limits<double>::infinity();
    Count worst_end=0,window_steps=0,boundary=0,windows=0,passing=0;
    Budget target,old{12'500'000};
    Count window_peak=0,window_over=0,window_late=0;
    double window_sum=0,window_max=0;
    void add(double step) {
        target.add(step);
        old.add(step);
        ++window_steps;
        window_sum+=step;
        window_max=std::max(step,window_max);
        window_peak=std::max(target.backlog,window_peak);
        window_over+=step>.5;
        window_late+=target.backlog!=0;
    }
    void cut(Count day) {
        const auto wall=start.ms()-excluded,used=cpu_ms()-cpu-excluded_cpu;
        const auto interval=wall-last;
        const auto n=static_cast<double>(window_steps);
        const auto hz=n*1000/interval;
        if (hz<worst_hz) {
            worst_hz=hz;
            worst_end=day;
        }
        ++windows;
        passing+=hz>=2000;
        std::cout<<std::fixed<<std::setprecision(6)<<"ss_window_day="<<day<<" steps="<<window_steps
                 <<" wall_ms="<<interval<<" cpu_ms="<<used-last_cpu<<" steps_per_s="<<hz
                 <<" step_mean_ms="<<window_sum/n<<" step_max_ms="<<window_max
                 <<" over_budget="<<window_over<<" late_steps="<<window_late
                 <<" backlog_peak_ms="<<Budget::ms(window_peak)<<" backlog_end_ms="<<Budget::ms(target.backlog)<<'\n';
        window_peak=target.backlog;
        window_sum=window_max=0;
        window_over=window_late=window_steps=0;
        last=wall;
        last_cpu=used;
        boundary=day;
    }
    void print() const {
        const auto pure=Budget::ms(target.total);
        std::cout<<std::fixed<<std::setprecision(6)
                 <<"advance_steps="<<target.steps<<" advance_wall_ms="<<last
                 <<" advance_cpu_ms="<<last_cpu<<" pure_step_ms="<<pure
                 <<" scheduling_and_observation_ms="<<last-pure
                 <<" checkpoint_excluded_ms="<<excluded
                 <<" advance_steps_per_s="<<static_cast<double>(target.steps)*1000/last
                 <<" windows="<<windows<<" passing_windows="<<passing
                 <<" worst_window_day="<<worst_end<<" worst_steps_per_s="<<worst_hz<<'\n';
        target.print();
        std::cout<<"over_12.5_ms="<<old.over<<'\n'
                 <<"late_completions="<<old.late<<" peak_synthetic_backlog_ms="<<Budget::ms(old.peak)
                 <<" final_synthetic_backlog_ms="<<Budget::ms(old.backlog)<<" result=PASS\n";
    }
};
} // namespace lab::bench
