#pragma once
#include <meridian/membership.hpp>
#include <meridian/archive.hpp>

namespace meridian {

struct Increment {
    GroupId group;
    std::uint64_t amount;
};
struct AccrualState {
    MembershipState index;
    std::vector<std::uint64_t> sums,offsets;
    std::uint64_t bound=0;
    bool operator==(const AccrualState&) const = default;
};

// Exact, non-negative additive quantities shared by all members of a group.
// Units are per handle, not multiplied by its weight. An increment applies
// before moves at the same boundary. Capture a retiring handle's final value
// before removing it (post final increments in an earlier batch if needed).
class Accrual {
public:
    explicit Accrual(MembershipState initial={});
    [[nodiscard]] const Membership& membership() const noexcept { return index_; }
    [[nodiscard]] std::uint64_t value(Handle member) const;
    // Each group occurs at most once per batch. Each member may move once.
    // Fails atomically on invalid membership or overflow of a conservative
    // upper bound (sum of each batch's largest increment).
    [[nodiscard]] bool apply(std::span<const Increment> credits,std::span<const Move> moves={});
    [[nodiscard]] bool apply(std::span<const Increment> credits,std::span<const Move> moves,
                             MembershipScratch* scratch);
    void grow(std::uint32_t extent);
    [[nodiscard]] AccrualState snapshot() const;
    [[nodiscard]] bool restore(AccrualState state);
    // Fork at a simulation barrier. The inverse index is not retained.
    // Frozen::write() can run on a background thread while apply() continues.
    class Frozen {
        friend class Accrual;
        Membership::Frozen index_;
        std::vector<std::uint64_t> sums_;
        detail::PagedArray<std::uint64_t> offsets_;
        std::uint64_t bound_{};
    public:
        void write(ArchiveWriter& out,std::uint32_t tag) const;
    };
    [[nodiscard]] Frozen freeze() const;
    // Payload in slot and offset pages no longer shared with the given version.
    [[nodiscard]] std::uint64_t detached_bytes(const Frozen& base) const noexcept;
    void write(ArchiveWriter& out,std::uint32_t tag) const;
    static Accrual read(ArchiveReader& in,std::uint32_t tag,std::uint32_t max_groups,
                        std::uint32_t max_slots);
private:
    Membership index_;
    bool install(Frozen state);
    std::vector<std::uint64_t> sums_;
    detail::PagedArray<std::uint64_t> offsets_;
    std::vector<std::uint8_t> marked_;
    std::uint64_t bound_=0;
};
} // namespace meridian
