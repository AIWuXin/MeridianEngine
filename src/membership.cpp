#include <meridian/membership.hpp>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
struct Bucket {
    std::vector<U32> slots;
    U64 units=0;
};
struct Edit {
    GroupId group;
    U32 slot,units;
};
}
struct MembershipScratch::Impl {
    std::vector<Move> moves;
    std::vector<Edit> edits;
    std::vector<std::pair<U32,Bucket>> staged;
    U32 limit{};
    U64 indexed{};
    std::vector<U32> lookup;
    std::vector<std::vector<Edit>> lists;
};
MembershipScratch::MembershipScratch():impl_(std::make_unique<Impl>()) {}
MembershipScratch::MembershipScratch(U32 group_limit):MembershipScratch() {impl_->limit=group_limit;}
U64 MembershipScratch::indexed_batches() const noexcept {return impl_->indexed;}
MembershipScratch::~MembershipScratch()=default;
struct Membership::Impl {
    detail::PagedArray<Assignment> slots;
    std::vector<Bucket> groups;
    U64 total=0;
    U32 live=0;
    bool load(U32 group_count) {
        groups.resize(group_count);
        std::vector<U32> counts(group_count);
        for (U32 i=0;i<slots.size();++i) {
            const auto [generation,g,units]=slots[i];
            if (generation && !(generation&1u)) return false;
            if (g==no_group) {
                if (units) return false;
                continue;
            }
            if (!generation || g>=group_count || !units) return false;
            ++counts[g];
            groups[g].units+=units;
            ++live;
            total+=units;
        }
        for (U32 i=0;i<group_count;++i) groups[i].slots.reserve(counts[i]);
        for (U32 i=0;i<slots.size();++i) {
            const auto g=slots[i].group;
            if (g!=no_group) groups[g].slots.push_back(i);
        }
        return true;
    }
    bool valid(const Move& m) const noexcept {
        const auto [id,from,to,n]=m;
        if (!(id.generation&1u) || id.slot>=slots.size() ||
            (to!=no_group && to>=groups.size())) return false;
        const auto& old=slots[id.slot];
        if (old.group!=from) return false;
        if (from==no_group) return to!=no_group && n && id.generation>old.generation;
        if (id.generation!=old.generation) return false;
        if (to==no_group) return !n;
        return to!=from || n;
    }
    // Build a sorted, detached inverse list in a recyclable buffer. Fast
    // for adjacent removals or insertions, including empty vessel groups.
    // The old and new vectors are swapped only after ALL rows validate
    // and every protected slot page has been made writable.
    void merge_into(GroupId g,std::span<const Edit> changes,Bucket& next) const {
        const auto& src=groups[g];
        auto count=src.slots.size();
        next.units=src.units;
        for (auto e:changes) {
            const auto old=slots[e.slot];
            if (old.group==g) { --count; next.units-=old.units; }
            if (e.units) { ++count; next.units+=e.units; }
        }
        next.slots.clear();
        next.slots.reserve(count);
        auto first=src.slots.begin();
        const auto end=src.slots.end();
        for (auto e:changes) {
            if (first!=end && *first<e.slot) {
                const auto hit=std::lower_bound(first+1,end,e.slot);
                next.slots.insert(next.slots.end(),first,hit);
                first=hit;
            }
            if (first!=end && *first==e.slot) ++first;
            if (e.units) next.slots.push_back(e.slot);
        }
        if (first!=end) next.slots.insert(next.slots.end(),first,end);
    }
    Bucket merge(GroupId g,std::span<const Edit> changes) const {
        const auto& src=groups[g];
        Bucket next;
        auto count=src.slots.size();
        next.units=src.units;
        for (auto e:changes) {
            const auto old=slots[e.slot];
            if (old.group==g) { --count; next.units-=old.units; }
            if (e.units) { ++count; next.units+=e.units; }
        }
        next.slots.reserve(count);
        auto first=src.slots.begin();
        for (auto e:changes) {
            const auto hit=std::lower_bound(first,src.slots.end(),e.slot);
            next.slots.insert(next.slots.end(),first,hit);
            first=hit;
            if (first!=src.slots.end() && *first==e.slot) ++first;
            if (e.units) next.slots.push_back(e.slot);
        }
        next.slots.insert(next.slots.end(),first,src.slots.end());
        return next;
    }
};
Membership::Membership(MembershipState state) {
    if (!restore(std::move(state))) throw std::invalid_argument("invalid ownership records");
}
Membership::~Membership()=default;
Membership::Membership(Membership&&) noexcept=default;
Membership& Membership::operator=(Membership&&) noexcept=default;
U32 Membership::size() const noexcept { return impl_->live; }
U32 Membership::extent() const noexcept { return static_cast<U32>(impl_->slots.size()); }
U32 Membership::groups() const noexcept { return static_cast<U32>(impl_->groups.size()); }
U64 Membership::units() const noexcept { return impl_->total; }
Membership Membership::branch() const {
    Membership copy;
    copy.impl_=std::make_unique<Impl>(*impl_);
    return copy;
}
Membership::Frozen Membership::freeze() const {
    Frozen result;
    result.groups_=groups();
    result.slots_=impl_->slots;
    return result;
}
U64 Membership::detached_bytes(const Frozen& base) const noexcept {
    return impl_->slots.detached_bytes(base.slots_);
}
Assignment Membership::at(U32 i) const {
    if (i>=extent()) throw std::out_of_range("invalid slot");
    return impl_->slots[i];
}
GroupId Membership::owner(Handle h) const noexcept {
    if (h.slot>=extent()) return no_group;
    const auto& s=impl_->slots[h.slot];
    return s.generation==h.generation?s.group:no_group;
}
GroupView Membership::group(GroupId g) const {
    auto& b=impl_->groups.at(g);
    return {b.slots,b.units};
}
void Membership::grow(U32 n) {
    if (n<extent()) throw std::invalid_argument("cannot forget generations");
    impl_->slots.grow(n);
}
bool Membership::apply(std::span<const Move> input) {
    return apply(input,nullptr);
}
bool Membership::apply(std::span<const Move> input,MembershipScratch* scratch) {
    if (input.empty()) return true;
    if (input.size()>extent()) return false;
    auto& p=*impl_;
    MembershipScratch::Impl local;
    auto& temp=scratch?*scratch->impl_:local;
    auto& moves=temp.moves;
    auto& edits=temp.edits;
    auto& staged=temp.staged;
    // Each valid pre-existing slot occurs in exactly one source group.
    // Check uniqueness in that group's edits. In particular both removal
    // and reweighting create one edit of the old group. Enrolments have
    // no source, so that case still uses the full sort by slot.
    const bool grouped=temp.limit && groups()<=temp.limit && std::none_of(input.begin(),input.end(),
        [](const Move& m){return m.from==no_group;});
    std::size_t used=0;
    if (grouped) {
        temp.lookup.resize(groups());
        auto append=[&](U32 group,U32 slot,U32 units) {
            auto& i=temp.lookup[group];
            // Prior calls may have used a different index or failed midway.
            // Only the verified prefix belongs to this transaction.
            if (i>=used || staged[i].first!=group) {
                if (staged.size()==used) staged.emplace_back();
                if (temp.lists.size()==used) temp.lists.emplace_back();
                i=static_cast<U32>(used++);
                staged[i].first=group;
                temp.lists[i].clear();
            }
            temp.lists[i].push_back({group,slot,units});
        };
        for (const auto& m:input) {
            if (!p.valid(m)) return false;
            const auto i=m.member.slot;
            if (m.from!=m.to) append(m.from,i,0);
            if (m.to!=no_group) append(m.to,i,m.units?m.units:p.slots[i].units);
        }
        for (std::size_t k=0;k<used;++k) {
            auto& list=temp.lists[k];
            const auto less=[](Edit a,Edit b){return a.slot<b.slot;};
            if (!std::is_sorted(list.begin(),list.end(),less)) std::sort(list.begin(),list.end(),less);
            for (std::size_t i=1;i<list.size();++i) if (list[i-1].slot==list[i].slot) return false;
        }
        for (std::size_t k=0;k<used;++k)
            p.merge_into(staged[k].first,temp.lists[k],staged[k].second);
    } else {
        moves.assign(input.begin(),input.end());
        std::sort(moves.begin(),moves.end(),[](auto& a,auto& b){return a.member.slot<b.member.slot;});
        edits.clear();
        edits.reserve(moves.size()*2);
        U32 prev=UINT32_MAX;
        for (auto m:moves) {
            const auto i=m.member.slot;
            if (i==prev || !p.valid(m)) return false;
            prev=i;
            if (m.from!=no_group && m.from!=m.to) edits.push_back({m.from,i,0});
            if (m.to!=no_group) edits.push_back({m.to,i,m.units?m.units:p.slots[i].units});
        }
        std::sort(edits.begin(),edits.end(),[](auto& a,auto& b){
            return std::tie(a.group,a.slot)<std::tie(b.group,b.slot);
        });
        for (std::size_t begin=0;begin<edits.size();) {
            const auto g=edits[begin].group;
            auto end=begin+1;
            while (end<edits.size() && edits[end].group==g) ++end;
            const auto set=std::span{edits}.subspan(begin,end-begin);
            if (scratch) {
                if (staged.size()==used) staged.emplace_back();
                staged[used].first=g;
                p.merge_into(g,set,staged[used].second);
            } else staged.emplace_back(g,p.merge(g,set));
            ++used;
            begin=end;
        }
        input=moves;
    }
    // Allocation failure must leave both the reverse index and live rows
    // untouched. No other writer can fork this version during apply().
    for (auto m:input) static_cast<void>(p.slots.edit(m.member.slot));
    for (auto& [id,bucket]:std::span{staged}.first(used)) std::swap(p.groups[id],bucket);
    for (auto m:input) {
        auto& old=p.slots.edit(m.member.slot);
        const auto units=m.to==no_group?0:m.units?m.units:old.units;
        if (m.from==no_group) ++p.live;
        if (m.to==no_group) --p.live;
        p.total=p.total-old.units+units;
        old={m.member.generation,m.to,units};
    }
    if (grouped) ++temp.indexed;
    return true;
}
MembershipState Membership::snapshot() const { return {groups(),impl_->slots.flatten()}; }
bool Membership::restore(MembershipState state) {
    if (state.slots.size()>UINT32_MAX) return false;
    Frozen next;
    next.groups_=state.groups;
    next.slots_=detail::PagedArray<Assignment>(state.slots);
    return install(std::move(next));
}
bool Membership::install(Frozen state) {
    auto p=std::make_unique<Impl>();
    p->slots=std::move(state.slots_);
    if (!p->load(state.groups_)) return false;
    impl_.swap(p);
    return true;
}
bool Membership::audit() const {
    U64 total=0,count=0;
    for (U32 g=0;g<groups();++g) {
        auto b=group(g);
        U64 units=0;
        for (std::size_t i=0;i<b.slots.size();++i) {
            const auto index=b.slots[i];
            if (index>=extent() || (i && index<=b.slots[i-1])) return false;
            auto s=at(index);
            if (s.group!=g || !(s.generation&1u) || !s.units) return false;
            units+=s.units;
        }
        if (units!=b.units) return false;
        count+=b.slots.size();
        total+=units;
    }
    return total==units() && count==size();
}
} // namespace meridian
