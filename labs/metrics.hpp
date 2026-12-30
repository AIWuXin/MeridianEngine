#pragma once

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__linux__)
#include <sys/resource.h>
#include <time.h>
#endif

namespace lab {
using Clock = std::chrono::steady_clock;
struct Stopwatch {
    Clock::time_point start = Clock::now();
    double ms() const noexcept {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }
};

// Diagnose unusually long steps without changing priority, affinity or
// system clocks. Windows counts per-thread cycles (not elapsed time).
// Linux exposes the scheduled CPU time of this thread in nanoseconds.
struct ThreadWork {
#ifdef _WIN32
    static constexpr auto unit="cycles";
    static std::uint64_t sample() noexcept {
        ULONG64 cycles=0;
        return QueryThreadCycleTime(GetCurrentThread(),&cycles)?cycles:0;
    }
#elif defined(__linux__)
    static constexpr auto unit="cpu_ns";
    static std::uint64_t sample() noexcept {
        timespec stamp{};
        if (clock_gettime(CLOCK_THREAD_CPUTIME_ID,&stamp)) return 0;
        return static_cast<std::uint64_t>(stamp.tv_sec)*1'000'000'000+stamp.tv_nsec;
    }
#else
    static constexpr auto unit="unavailable";
    static std::uint64_t sample() noexcept { return 0; }
#endif
    static std::uint64_t since(std::uint64_t from) noexcept {
        auto now=sample();
        return from && now>=from?now-from:0;
    }
};

struct Samples {
    std::vector<double> data;
    void add(double ms) { data.push_back(ms); }
    void print(std::string_view name) const {
        if (data.empty()) return;
        auto s = data;
        std::sort(s.begin(), s.end());
        const auto n = static_cast<double>(s.size());
        const auto q = [&](double p) {
            return s[static_cast<std::size_t>(std::ceil(n * p)) - 1];
        };
        std::cout << std::fixed << std::setprecision(6) << name << " n=" << s.size()
                  << " mean_ms=" << std::accumulate(s.begin(), s.end(), 0.) / n
                  << " p50_ms=" << q(.50) << " p95_ms=" << q(.95)
                  << " p99_ms=" << q(.99) << " max_ms=" << s.back()
                  << " worst_index=" << (std::max_element(data.begin(), data.end()) - data.begin())
                  << '\n';
    }
};

inline void memory() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX info{};
    info.cb = sizeof(info);
    if (GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&info), sizeof(info))) {
        std::cout << "process working_set_bytes=" << info.WorkingSetSize
                  << " peak_working_set_bytes=" << info.PeakWorkingSetSize
                  << " private_bytes=" << info.PrivateUsage << '\n';
    }
#elif defined(__linux__)
    struct rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0)
        std::cout << "process peak_rss_kib=" << usage.ru_maxrss << '\n';
#endif
}
inline std::uint32_t number(std::string_view s, unsigned lo, unsigned hi) {
    std::uint32_t value{};
    const auto* end = s.data() + s.size();
    auto [pos, err] = std::from_chars(s.data(), end, value);
    if (err != std::errc{} || pos != end || value < lo || value > hi)
        throw std::invalid_argument("numeric argument out of range");
    return value;
}
inline void require(bool good, const char* message) {
    if (!good) throw std::runtime_error(message);
}
} // namespace lab
