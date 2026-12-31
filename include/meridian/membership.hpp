#pragma once

#include <meridian/table.hpp>
#include <memory>
#include <meridian/detail/paged_array.hpp>

namespace meridian {
using GroupId=std::uint32_t;
inline constexpr GroupId no_group=UINT32_MAX;

// One slot per stable handle. An empty slot remembers the last live
// generation; re-enrolment with that generation is forbidden.
struct Assignment {
    std::uint32_t generation=0;
    GroupId group=no_group;
    std::uint32_t units=0;
    bool operator==(const Assignment&) const = default;
};
struct MembershipState {
    std::uint32_t groups=0;
    std::vector<Assignment> slots;
    bool operator==(const MembershipState&) const = default;
};
struct Move {
    Handle member;
    GroupId from,to;
    // Zero retains the current weight on a move. Enrolment requires a
    // positive weight. Retirement requires zero and to==no_group.
    std::uint32_t units=0;
};
struct GroupView {
    std::span<const std::uint32_t> slots; // Ascending, no duplicates.
    std::uint64_t units;
};

// Optional owner-local temporary storage for repeated transfer batches.
// Holds no borrowed views. Reusing or discarding it cannot change ownership.
// A workspace cannot be used concurrently or shared across active calls.
class MembershipScratch {
    friend class Membership;
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    MembershipScratch();
    // Permit a reusable group -> work-list index up to this many groups.
    // Above the limit or on enrolment, use the ordinary sorted transaction.
    explicit MembershipScratch(std::uint32_t group_limit);
    [[nodiscard]] std::uint64_t indexed_batches() const noexcept;
    ~MembershipScratch();
    MembershipScratch(const MembershipScratch&)=delete;
    MembershipScratch& operator=(const MembershipScratch&)=delete;
};

// A materialized inverse index of exclusive, weighted ownership. A journey
// may itself own a group. The caller chooses the significance of weights,
// which social/economic links persist, and when detailed processing is due.
class Membership {
public:
    explicit Membership(MembershipState state={});
    ~Membership();
    Membership(Membership&&) noexcept;
    Membership& operator=(Membership&&) noexcept;
    Membership(const Membership&)=delete;
    Membership& operator=(const Membership&)=delete;
    [[nodiscard]] std::uint32_t extent() const noexcept;
    [[nodiscard]] std::uint32_t size() const noexcept;
    [[nodiscard]] std::uint32_t groups() const noexcept;
    [[nodiscard]] std::uint64_t units() const noexcept;
    // Capture only the primary records. The inverse index is derived on
    // restore. A frozen version may be read or released on another thread.
    class Frozen {
        friend class Membership;
        friend class Accrual;
        std::uint32_t groups_{};
        detail::PagedArray<Assignment> slots_;
    public:
        [[nodiscard]] std::uint32_t groups() const noexcept { return groups_; }
        [[nodiscard]] std::uint32_t extent() const noexcept { return slots_.size(); }
        [[nodiscard]] std::uint32_t page_count() const noexcept { return slots_.pages(); }
        [[nodiscard]] std::span<const Assignment> page(std::uint32_t p) const {
            return slots_.page(p);
        }
        [[nodiscard]] MembershipState snapshot() const { return {groups_,slots_.flatten()}; }
    };
    [[nodiscard]] Frozen freeze() const;
    // Copy the reverse index and share slot pages for a staged transaction.
    [[nodiscard]] Membership branch() const;
    [[nodiscard]] std::uint64_t detached_bytes(const Frozen& base) const noexcept;
    [[nodiscard]] Assignment at(std::uint32_t slot) const;
    [[nodiscard]] GroupId owner(Handle h) const noexcept;
    // Views are borrowed until the next edit affecting that group or restore.
    [[nodiscard]] GroupView group(GroupId id) const;
    void grow(std::uint32_t extent);
    // All or nothing. No repeated slot, stale handle or incorrect prior owner.
    // Only the affected groups are rebuilt. Order of the edits is immaterial.
    [[nodiscard]] bool apply(std::span<const Move> batch);
    [[nodiscard]] bool apply(std::span<const Move> batch,MembershipScratch* scratch);
    [[nodiscard]] MembershipState snapshot() const;
    [[nodiscard]] bool restore(MembershipState state);
    [[nodiscard]] bool audit() const;
private:
    friend class Accrual;
    bool install(Frozen state);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian
