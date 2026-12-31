#include <meridian/accrual.hpp>
#include <algorithm>
#include <stdexcept>

namespace meridian {
using U32=std::uint32_t;
using U64=std::uint64_t;
Accrual::Accrual(MembershipState initial)
    : index_(std::move(initial)),sums_(index_.groups()),offsets_(index_.extent()),
      marked_(index_.groups()) {}
U64 Accrual::value(Handle member) const {
    const auto g=index_.owner(member);
    if (g==no_group) throw std::out_of_range("stale member");
    return offsets_[member.slot]+sums_[g];
}
bool Accrual::apply(std::span<const Increment> credits,std::span<const Move> moves) {
    return apply(credits,moves,nullptr);
}
bool Accrual::apply(std::span<const Increment> credits,std::span<const Move> moves,MembershipScratch* scratch) {
    U64 largest=0;
    std::size_t valid=0;
    for (auto [group,amount]:credits) {
        if (group>=marked_.size() || marked_[group]) break;
        marked_[group]=1;
        largest=std::max(largest,amount);
        ++valid;
    }
    for (auto c:credits.first(valid)) marked_[c.group]=0;
    if (valid!=credits.size() || largest>UINT64_MAX-bound_) return false;
    if (moves.size()>offsets_.size()) return false;
    for (auto m:moves) {
        if (m.member.slot>=offsets_.size()) return false;
        static_cast<void>(offsets_.edit(m.member.slot));
    }
    if (!index_.apply(moves,scratch)) return false;
    bound_+=largest;
    for (auto [group,amount]:credits) sums_[group]+=amount;
    // Offsets are differences modulo 2^64. True sums never wrap: at most
    // one credit per group and the sum of maxima bounds every live value.
    for (auto m:moves) {
        auto& offset=offsets_.edit(m.member.slot);
        const auto before=m.from==no_group?0:offset+sums_[m.from];
        offset=m.to==no_group?0:before-sums_[m.to];
    }
    return true;
}
void Accrual::grow(U32 extent) {
    offsets_.reserve(extent);
    index_.grow(extent);
    offsets_.grow(extent);
}
AccrualState Accrual::snapshot() const {
    return {index_.snapshot(),sums_,offsets_.flatten(),bound_};
}
Accrual::Frozen Accrual::freeze() const {
    Frozen result;
    result.index_=index_.freeze();
    result.sums_=sums_;
    result.offsets_=offsets_;
    result.bound_=bound_;
    return result;
}
U64 Accrual::detached_bytes(const Frozen& base) const noexcept {
    return index_.detached_bytes(base.index_)+offsets_.detached_bytes(base.offsets_);
}
bool Accrual::restore(AccrualState state) {
    if (state.index.slots.size()>UINT32_MAX || state.sums.size()!=state.index.groups ||
        state.offsets.size()!=state.index.slots.size()) return false;
    Frozen next;
    next.index_.groups_=state.index.groups;
    next.index_.slots_=detail::PagedArray<Assignment>(state.index.slots);
    next.sums_=std::move(state.sums);
    next.offsets_=detail::PagedArray<U64>(state.offsets);
    next.bound_=state.bound;
    return install(std::move(next));
}
bool Accrual::install(Frozen s) {
    if (s.sums_.size()!=s.index_.groups() || s.offsets_.size()!=s.index_.extent()) return false;
    for (auto sum:s.sums_) if (sum>s.bound_) return false;
    for (U32 i=0;i<s.offsets_.size();++i) {
        const auto g=s.index_.slots_[i].group;
        if (g==no_group) {
            if (s.offsets_[i]) return false;
        } else if (g>=s.sums_.size() || s.offsets_[i]+s.sums_[g]>s.bound_) return false;
    }
    std::vector<std::uint8_t> blank(s.index_.groups());
    if (!index_.install(std::move(s.index_))) return false;
    sums_=std::move(s.sums_);
    offsets_=std::move(s.offsets_);
    bound_=s.bound_;
    marked_=std::move(blank);
    return true;
}
} // namespace meridian
