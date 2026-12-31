#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>

namespace meridian {
using Tick = std::uint64_t;

struct Range {
    std::uint32_t begin;
    std::uint32_t end;
    constexpr std::uint32_t size() const noexcept { return end - begin; }
};

// Freeze extent for one cycle to visit every slot exactly once, including
// tombstones which the caller can mask out. No per-row timer is needed.
constexpr Range periodic_slice(std::uint32_t extent, Tick tick, std::uint32_t period) {
    if (period == 0) throw std::invalid_argument("zero period");
    const auto part = tick % period;
    return {static_cast<std::uint32_t>(part * extent / period),
            static_cast<std::uint32_t>((part + 1) * extent / period)};
}

// Wall time is a producer of work, never part of the deterministic world.
// Consume ticks only when they have actually been simulated.
class FixedClock {
public:
    explicit FixedClock(std::uint32_t hz) : hz_(hz) {
        if (!hz) throw std::invalid_argument("zero frequency");
    }
    void accrue(std::chrono::nanoseconds elapsed, std::uint32_t speed = 1) {
        if (elapsed.count() < 0) throw std::invalid_argument("negative elapsed");
        const auto rate = std::uint64_t{hz_} * speed;
        if (!rate) return;
        const auto ns = static_cast<std::uint64_t>(elapsed.count());
        if (ns > (UINT64_MAX - units_) / rate) throw std::overflow_error("clock backlog");
        units_ += ns * rate;
    }
    [[nodiscard]] Tick due() const noexcept { return units_ / second; }
    [[nodiscard]] double interpolation() const noexcept {
        return static_cast<double>(units_ % second) / second;
    }
    void consume(Tick ticks) {
        if (ticks > due()) throw std::out_of_range("unearned ticks");
        units_ -= ticks * second;
    }
private:
    static constexpr std::uint64_t second = 1'000'000'000;
    std::uint64_t units_ = 0;
    std::uint32_t hz_;
};

// Stateless integer draws. Change the stream or occurrence, not a shared RNG.
// SplitMix64 finalizer, for simulation and reproducibility only.
constexpr std::uint64_t mix64(std::uint64_t x) noexcept {
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
constexpr std::uint64_t draw(std::uint64_t seed, std::uint64_t id,
        std::uint64_t stream, std::uint64_t occurrence) noexcept {
    const auto key = mix64(seed + 0x9e3779b97f4a7c15ULL) ^ mix64(id + 0xd1b54a32d192ed03ULL);
    return mix64(mix64(key + stream) + occurrence);
}

// Immutable prefix for repeated calls to draw with the same identity,
// seed and stream. No cursor. Each occurrence still evaluates separately.
class DrawSeries {
    std::uint64_t prefix_;

public:
    constexpr DrawSeries(std::uint64_t seed, std::uint64_t id, std::uint64_t stream) noexcept
        : prefix_(mix64((mix64(seed + 0x9e3779b97f4a7c15ULL) ^
                         mix64(id + 0xd1b54a32d192ed03ULL)) + stream)) {}
    [[nodiscard]] constexpr std::uint64_t operator()(std::uint64_t occurrence) const noexcept {
        return mix64(prefix_ + occurrence);
    }
};
} // namespace meridian
