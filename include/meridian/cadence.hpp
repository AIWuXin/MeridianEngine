#pragma once

#include <meridian/time.hpp>
#include <memory>
#include <span>
#include <vector>

namespace meridian {

// A phase is an absolute residue at which a period normally ends. A period
// of 1 closes every tick. The caller selects these rates, never a viewport.
struct CadenceSlot {
    Tick since;
    std::uint32_t period, phase;
    bool operator==(const CadenceSlot&) const = default;
};
struct CadenceState {
    Tick now;
    std::vector<CadenceSlot> slots;
    bool operator==(const CadenceState&) const = default;
};
struct Boundary {
    std::uint32_t subject;
    std::uint32_t period=0, phase=0;  // Zero period just flushes at this time.
};
struct Window {
    std::uint32_t subject;
    Tick begin,end;
    std::uint32_t period;
    bool operator==(const Window&) const = default;
};

// Tracks gap-free [begin,end) integration windows for independent systems.
// Close due and affected windows first. Then commit arrivals, ownership or
// rate changes at end. Only the application can supply a valid bulk rule.
class Cadence {
public:
    explicit Cadence(std::uint32_t subjects,std::uint32_t period=1,Tick at=0);
    ~Cadence();
    Cadence(Cadence&&) noexcept;
    Cadence& operator=(Cadence&&) noexcept;
    Cadence(const Cadence&)=delete;
    Cadence& operator=(const Cadence&)=delete;
    [[nodiscard]] Tick now() const noexcept;
    [[nodiscard]] Tick next() const noexcept;
    [[nodiscard]] CadenceSlot slot(std::uint32_t subject) const;
    // end must advance and cannot skip a scheduled close. Subject order in
    // the result is canonical. Each affected subject occurs exactly once,
    // including simultaneous deadlines and explicit interruptions.
    [[nodiscard]] std::span<const Window> close(Tick end,
                                                std::span<const Boundary> changes={});
    [[nodiscard]] CadenceState snapshot() const;
    [[nodiscard]] bool restore(CadenceState state);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
