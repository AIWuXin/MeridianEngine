#include "check.hpp"
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <cstdio>
#include <random>

namespace {
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
using Links=std::vector<Link>;
constexpr std::array<RouteProfile,4> profiles{{{1,1},{3,1},{2,2},{UINT32_MAX,3}}};
U64 checked=0;
void verify(Routes& a,Routes& b) {
    for (auto p:profiles) for (NodeId v=0;v<a.nodes();++v)
        for (NodeId u=0;u<a.nodes();++u) {
            const auto normal=a.next(u,v,p.access,p.units);
            const auto index=b.next(u,v,p.access,p.units);
            if (index!=normal) {
                std::fprintf(stderr,"n=%u from=%u to=%u mask=%u units=%u expected=(%u,%llu) got=(%u,%llu)\n",
                    a.nodes(),u,v,p.access,p.units,normal.via,static_cast<unsigned long long>(normal.cost),
                    index.via,static_cast<unsigned long long>(index.cost));
            }
            CHECK(index==normal);
            CHECK(b.first_link(u,v,p.access,p.units)==normal.via);
            ++checked;
        }
    CHECK(!a.stats().shortcut_queries && !b.stats().builds);
}
void scenario(U32 n,const Links& edges) {
    Routes a(n,edges,n*4+1),b(n,edges,1);
    CHECK(!b.prepare_hubs());
    std::array<LinkId,2> hot{0,1};
    auto count=std::min<std::size_t>(edges.size(),2);
    CHECK(b.prepare_profiles(profiles,std::span{hot}.first(count)));
    CHECK(!b.prepare_hubs(1) && !b.stats().hub_bytes && !b.stats().hub_profiles);
    CHECK(b.prepare_hubs() && b.stats().hub_profiles==4);
    auto bytes=b.stats().hub_bytes;
    CHECK(bytes>0 && bytes<=64ull<<20 && b.stats().hub_entries>=b.stats().indexed_nodes*4);
    CHECK(!b.prepare_hubs(bytes-1) && b.stats().hub_bytes==bytes);
    CHECK(b.prepare_hubs(bytes));
    verify(a,b);
    if (count) {
        Passage x{UINT32_MAX,3,3};
        a.change(0,x);b.change(0,x);
        CHECK(b.stats().hub_bytes==bytes);
        verify(a,b);
    }
    if (edges.size()>2) {
        Passage p{1,8,UINT32_MAX};
        a.change(2,p);b.change(2,p);
        p.ticks=2;
        a.change(2,p);b.change(2,p);
        CHECK(!b.stats().hub_profiles && !b.stats().hub_bytes);
        verify(a,b);
        CHECK(b.prepare_hubs());
        verify(a,b);
        p.capacity=1;
        a.change(2,p);b.change(2,p);
        CHECK(b.stats().hub_profiles==2);
        verify(a,b);
        CHECK(!b.prepare_hubs(b.stats().hub_bytes));
        CHECK(b.stats().hub_profiles==2);
        CHECK(b.prepare_hubs() && b.stats().hub_profiles==4);
    }
    CHECK(b.prepare_shortcuts() && !b.stats().hub_profiles);
}
void transfers() {
    Links links{{0,1,{3,2}},{1,2,{1,2}},{2,3,{4,1}},{1,3,{5,3}},{0,2,{4,3}},{2,0,{2}}};
    Transit t(4,links);
    CHECK(!t.prepare_hubs());
    CHECK(t.prepare_routes(UINT32_MAX,std::array<LinkId,1>{0}) && t.prepare_hubs());
    CHECK(t.route(0,3)==Hop{0,8});
    CHECK(t.network().stats().hub_queries==1);
    CHECK(t.submit({3,0,3}) && t.step().empty());
    t.change(0,{3,0});
    CHECK(t.route(0,3)==Hop{4,8});
    auto saved=t.snapshot();
    CHECK(t.restore(saved) && t.snapshot()==saved && t.network().stats().hub_profiles==1);
    CHECK(t.route(0,3)==Hop{4,8});
    Transit alternative(4,links);
    CHECK(t.exchange_passages(alternative) && !t.network().stats().hub_profiles);
    CHECK(t.exchange_passages(alternative) && t.network().stats().hub_profiles);
    CHECK(t.restore(saved) && t.network().stats().hub_profiles==1);
    for (U32 k=0;k<7;++k) CHECK(t.step().empty());
    auto arrival=t.step();
    CHECK(arrival.size()==1 && arrival.front().id==3 && arrival.front().finish==8);
}
} // namespace
int main() {
    transfers();
    scenario(4,{});
    scenario(6,{{0,0,{}},{5,5,{}},{0,1,{UINT32_MAX,3}},{1,2,{UINT32_MAX,3}},
        {2,3,{UINT32_MAX,3}},{1,4,{1,2}},{4,0,{1,1}}});
    scenario(9,{{0,1,{}},{2,3,{}},{0,1,{}},{0,4,{}},{1,2,{}},{2,1,{}},{3,2,{}},
        {4,3,{}},{4,5,{}},{5,6,{}},{6,3,{}},{5,2,{}},{1,6,{3}},{7,6,{}},{6,7,{}}});
    std::mt19937 rng(431);
    auto any=[&](U32 n){return static_cast<U32>(rng()%n);};
    for (int k=0;k<96;++k) {
        const auto n=3+any(31);
        Links links;
        const auto m=n*(2+any(4));
        for (U32 i=0;i<m;++i) {
            auto a=any(n),b=any(n);
            Passage p{1+any(4),any(5),any(4),any(2)};
            if (k%4==0) p={1,3,3,0};
            if (k%7==0) p={UINT32_MAX-any(2),3,3,0};
            links.push_back({a,b,p});
            if (any(4)==0) links.push_back({b,a,p});
        }
        scenario(n,links);
    }
    std::printf("all_pairs_checked=%llu\n",static_cast<unsigned long long>(checked));
}
