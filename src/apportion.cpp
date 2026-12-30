#include <meridian/apportion.hpp>
#include <algorithm>
#include <cstddef>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
struct Entry {
    U32 index,space,weight;
    U64 remainder;
};
} // namespace

Apportionment apportion(U32 total,std::span<const ShareLimit> limits) {
    using Error=ApportionError;
    if (limits.size()>UINT32_MAX) return {Error::too_many,{}};
    U64 reserved=0,room=0,weight=0;
    std::size_t eligible=0;
    // Every sum is bounded by (2^32 - 1)^2. Check all bounds before
    // allocation and never form a product of a 64-bit sum and a weight.
    for (auto s:limits) {
        if (s.minimum>s.maximum) return {Error::invalid_bounds,{}};
        reserved+=s.minimum;
        if (s.weight && s.maximum>s.minimum) {
            room+=s.maximum-s.minimum;
            weight+=s.weight;
            ++eligible;
        }
    }
    if (reserved>total) return {Error::insufficient_total,{}};
    U64 remaining=total-reserved;
    if (remaining>room) return {Error::insufficient_capacity,{}};
    Apportionment result;
    result.units.reserve(limits.size());
    std::vector<Entry> active;
    if (remaining) active.reserve(eligible);
    for (U32 i=0;i<limits.size();++i) {
        auto s=limits[i];
        result.units.push_back(s.minimum);
        if (remaining && s.weight && s.maximum>s.minimum)
            active.push_back({i,s.maximum-s.minimum,s.weight,0});
    }
    if (!remaining) return result;

    // A recipient hits its limit once the common units-per-weight ratio
    // reaches space / weight. Each such removal can only increase that
    // ratio for the remaining recipients. Process thresholds in order.
    std::sort(active.begin(),active.end(),[](const Entry& a,const Entry& b){
        const auto x=U64{a.space}*b.weight,y=U64{b.space}*a.weight;
        return x!=y?x<y:a.index<b.index;
    });
    auto first=active.begin();
    for (;first!=active.end();++first) {
        if (remaining*first->weight/weight<first->space) break;
        result.units[first->index]+=first->space;
        remaining-=first->space;
        weight-=first->weight;
    }
    if (!remaining) return result;

    // Positive unsaturated quotas now have a common denominator. There
    // are strictly fewer leftover units than active recipients. The total
    // comparator makes the winning set independent of library sort order.
    U64 left=remaining;
    for (auto it=first;it!=active.end();++it) {
        const auto product=remaining*it->weight;
        const auto base=static_cast<U32>(product/weight);
        result.units[it->index]+=base;
        left-=base;
        it->remainder=product%weight;
    }
    if (left) {
        const auto end=first+static_cast<std::ptrdiff_t>(left);
        std::nth_element(first,end,active.end(),[](const Entry& a,const Entry& b){
            return a.remainder!=b.remainder?a.remainder>b.remainder:a.index<b.index;
        });
        for (auto it=first;it!=end;++it) ++result.units[it->index];
    }
    return result;
}
} // namespace meridian
