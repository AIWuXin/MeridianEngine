#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace meridian {

// Applicant-proposing deferred acceptance. One applicant takes at most
// one place. Each row lists acceptable resources, best first. Smaller
// priority values win at a resource, with lower applicant id breaking ties.
// Ordinals must be stable across threads and saves. The host owns scoring.
inline constexpr std::uint32_t unmatched=UINT32_MAX;
struct Choice {
    std::uint32_t resource;
    std::uint32_t priority=0;
    bool operator==(const Choice&) const=default;
};
struct MatchInput {
    std::vector<std::uint32_t> capacity;
    // Row i uses choices[offsets[i] .. offsets[i+1]). Empty rows are legal.
    std::vector<std::uint32_t> offsets{0};
    std::vector<Choice> choices;
    bool operator==(const MatchInput&) const=default;
};
struct MatchStats {
    std::uint32_t proposals{},displacements{},assigned{},pending{};
    bool operator==(const MatchStats&) const=default;
};
struct Standing {
    std::uint32_t applicant,priority;
    bool operator==(const Standing&) const=default;
};
struct Proposal {
    std::uint32_t applicant,index; // zero-based ordinal within this row
    Choice choice;
    bool operator==(const Proposal&) const=default;
};

class Matching {
public:
    // Validates the complete input including duplicate resources per row.
    // Each dimension and the total number of choices must fit in uint32_t.
    explicit Matching(MatchInput input);
    ~Matching();
    Matching(Matching&&) noexcept;
    Matching& operator=(Matching&&) noexcept;
    Matching(const Matching&)=delete;
    Matching& operator=(const Matching&)=delete;

    // No allocations. One proposal tries exactly one untried choice.
    // Partial assignments are tentative. Commit only after finished().
    // A fixed input and stats().proposals suffice to replay a partial run.
    std::uint32_t advance(std::uint32_t budget=UINT32_MAX) noexcept;
    [[nodiscard]] bool finished() const noexcept;
    [[nodiscard]] MatchStats stats() const noexcept;
    // Most recently committed proposal, independent of slice size.
    // Empty before the first proposal and after a successful restart.
    [[nodiscard]] std::optional<Proposal> last_proposal() const noexcept;
    [[nodiscard]] const MatchInput& input() const noexcept;
    [[nodiscard]] std::span<const std::uint32_t> assignments() const noexcept;
    [[nodiscard]] std::uint32_t tried(std::uint32_t applicant) const;
    [[nodiscard]] std::uint32_t filled(std::uint32_t resource) const;
    // The worst incumbent only when the actual positive quota is full.
    [[nodiscard]] std::optional<Standing> cutoff(std::uint32_t resource) const;
    // Begin again with the same rows. A size mismatch is rejected without
    // changing the current solution. Resets may allocate a larger heap.
    void restart(std::span<const std::uint32_t> capacity);
    [[nodiscard]] std::uint64_t storage_bytes() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};
} // namespace meridian
