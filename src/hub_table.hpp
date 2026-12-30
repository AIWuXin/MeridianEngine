#pragma once
#include "hub_scan.hpp"
#include <meridian/routes.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <vector>

namespace meridian::detail {
// Dense representation of monotone paths to ancestors. A common peak
// occurs at the same depth in both rows. Tree preorder and range minima
// give the common prefix length without chasing pointers on the hot path.
class HubTable {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    struct Row {
        U32 start,depth,preorder;
    };
    std::vector<Row> rows_;
    std::vector<U32> minima_,forward_,reverse_;
    U32 shift_{},mask_{};
    static constexpr U32 missing=0xc0000000u;
    static constexpr U32 finite=0x40000000u;
    U32 common(U32 x,U32 y) const noexcept {
        const auto lo=std::min(x,y)+1,hi=std::max(x,y);
        const auto len=hi-lo+1;
        const auto power=std::bit_width(len)-1;
        auto base=minima_.data()+power*rows_.size();
        return std::min(base[lo],base[hi+1-(1u<<power)]);
    }
    // A single direction uses fewer than 30 bits, carrying the first
    // original link in its low bits. Adding two usable labels leaves the
    // sign bit clear. Missing+missing wraps to 0x80000000 and missing+
    // finite stays above it, so unsigned minimum rejects both cases.
    HubScan best_pair=hub_scans().select();
public:
    template<class Shape,class Weights>
    bool build(const Shape& shape,const Weights& weights,U64 limit,U64& work) {
        const auto n=static_cast<U32>(shape.up.size());
        if (!n) return false;
        const auto levels=static_cast<U32>(std::bit_width(n));
        const U64 overhead=n*(sizeof(Row)+levels*sizeof(U32));
        if (overhead>limit) return false;
        // Each input edge already has a valid 32-bit id. The bound on
        // the symbolic index keeps shift below 30. An overlarge finite
        // leg exits this representation, with no cost truncation.
        shift_=static_cast<U32>(std::bit_width(shape.direct.size()));
        if (shift_>=30) return false;
        mask_=(1u<<shift_)-1;
        std::vector<NodeId> order;
        order.reserve(n);
        for (auto u:shape.order) {
            if (shape.endpoint.empty()) order.push_back(u);
            else if (shape.endpoint[u].slot==UINT32_MAX) order.push_back(shape.endpoint[u].hub);
        }
        std::vector<U32> size(n,1),next(n);
        for (auto u:order) {
            const auto p=shape.parent[u];
            if (p!=UINT32_MAX) size[p]+=size[u];
        }
        rows_.resize(n);
        minima_.resize(levels*n);
        U64 total=0;
        U32 forest=0;
        for (auto it=order.rbegin();it!=order.rend();++it) {
            const auto u=*it,p=shape.parent[u];
            auto& at=p==UINT32_MAX?forest:next[p];
            const U32 depth=p==UINT32_MAX?1:rows_[p].depth+1;
            rows_[u]={static_cast<U32>(total),depth,at};
            next[u]=at+1;
            // The minimum of parent depths over (lo,hi] is the depth of
            // the lowest common ancestor. Zero separates forest roots.
            minima_[at]=depth-1;
            at+=size[u];
            total+=depth;
            if (total>UINT32_MAX || total>(limit-overhead)/(2*sizeof(U32))) return false;
        }
        const auto cost_limit=finite>>shift_;
        for (U32 k=1;k<levels;++k) {
            auto prev=minima_.data()+(k-1)*n;
            const auto width=1u<<k;
            for (U32 i=0;i+width<=n;++i)
                prev[n+i]=std::min(prev[i],prev[i+width/2]);
        }
        forward_.assign(static_cast<U32>(total),missing);
        reverse_.assign(static_cast<U32>(total),missing);
        if (bytes()>limit) return false;
        for (auto it=order.rbegin();it!=order.rend();++it) {
            const auto u=*it;
            auto a=forward_.data()+rows_[u].start;
            auto b=reverse_.data()+rows_[u].start;
            a[rows_[u].depth-1]=b[rows_[u].depth-1]=0;
            for (auto [v,i]:shape.up[u]) {
                const auto row=rows_[v];
                if (work<row.depth) return false;
                work-=row.depth;
                const auto& w=weights[i];
                // For an upward leg the first edge always comes from u.
                // For a downward leg it is inherited, except at v itself.
                if (w.up.reachable()) {
                    if (w.up.cost>=cost_limit) return false;
                    const auto base=(static_cast<U32>(w.up.cost)<<shift_)|w.up.via;
                    const auto f=forward_.data()+row.start;
                    for (U32 k=0;k<row.depth;++k) if (f[k]!=missing) {
                        const auto candidate=base+(f[k]&~mask_);
                        if (candidate>=finite) return false;
                        a[k]=std::min(a[k],candidate);
                    }
                }
                if (w.down.reachable()) {
                    if (w.down.cost>=cost_limit) return false;
                    const auto base=static_cast<U32>(w.down.cost)<<shift_;
                    const auto r=reverse_.data()+row.start;
                    for (U32 k=0;k+1<row.depth;++k) if (r[k]!=missing) {
                        const auto candidate=base+r[k];
                        if (candidate>=finite) return false;
                        b[k]=std::min(b[k],candidate);
                    }
                    b[row.depth-1]=std::min(b[row.depth-1],base|w.down.via);
                }
            }
        }
        return true;
    }
    Hop search(NodeId from,NodeId to) const noexcept {
        if (from==to) return {no_link,0};
        const auto x=rows_[from],y=rows_[to];
        auto n=common(x.preorder,y.preorder);
        const auto* a=forward_.data()+x.start;
        const auto* b=reverse_.data()+y.start;
        U32 best=missing;
        if (n==x.depth) best=b[--n];
        best=best_pair(a,b,n,~mask_,best);
        return best<0x80000000u?Hop{best&mask_,best>>shift_}:Hop{};
    }
    U64 entries() const noexcept {return forward_.size();}
    U64 bytes() const noexcept {
        return rows_.capacity()*sizeof(Row)+
            (minima_.capacity()+forward_.capacity()+reverse_.capacity())*sizeof(U32);
    }
};
} // namespace meridian::detail
