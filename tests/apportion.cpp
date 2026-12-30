#include "check.hpp"
#include <meridian/apportion.hpp>
#include <array>
#include <algorithm>
#include <numeric>
#include <random>
#include <vector>

namespace {
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
using Limits=std::vector<ShareLimit>;
using Units=std::vector<U32>;

// Slow simultaneous saturation passes on small inputs. Award individual
// remaining units by rescanning every unsaturated recipient in input order.
Units reference(U32 total,const Limits& limits) {
    Units out;
    for (auto s:limits) {out.push_back(s.minimum); total-=s.minimum;}
    while (total) {
        U64 w=0;
        for (U32 i=0;i<limits.size();++i)
            if (out[i]!=limits[i].maximum) w+=limits[i].weight;
        CHECK(w);
        bool capped=false;
        const auto pool=total;
        for (U32 i=0;i<limits.size();++i) {
            const auto need=limits[i].maximum-out[i];
            if (need && need*w<=U64{pool}*limits[i].weight) {
                out[i]+=need;
                total-=need;
                capped=true;
            }
        }
        if (capped) continue;
        std::vector<U64> fractions(limits.size());
        for (U32 i=0;i<limits.size();++i) if (out[i]!=limits[i].maximum) {
            const auto product=U64{pool}*limits[i].weight;
            const auto floor=static_cast<U32>(product/w);
            total-=floor;
            out[i]+=floor;
            fractions[i]=product-floor*w;
        }
        while (total) {
            auto largest=std::max_element(fractions.begin(),fractions.end());
            CHECK(*largest);
            ++out[largest-fractions.begin()];
            --total;
            *largest=0;
        }
    }
    return out;
}
void random_cases() {
    std::mt19937 gen(998);
    auto draw=[&](U32 n){return static_cast<U32>(gen()%n);};
    for (U32 round=0;round<2500;++round) {
        Limits limits(draw(24));
        U32 lo=0,hi=0;
        for (auto& s:limits) {
            s.weight=draw(15);
            s.minimum=draw(7);
            s.maximum=s.minimum+draw(60);
            lo+=s.minimum;
            hi+=s.weight?s.maximum:s.minimum;
        }
        for (auto total:{lo,lo+draw(hi-lo+1),hi}) {
            const auto r=apportion(total,limits);
            CHECK(r.accepted() && reference(total,limits)==r.units);
            CHECK(std::accumulate(r.units.begin(),r.units.end(),U64{})==total);
            for (U32 i=0;i<limits.size();++i) {
                CHECK(r.units[i]>=limits[i].minimum && r.units[i]<=limits[i].maximum);
                if (!limits[i].weight) CHECK(r.units[i]==limits[i].minimum);
            }
        }
        if (lo) CHECK(apportion(lo-1,limits).error==ApportionError::insufficient_total);
        CHECK(apportion(hi+1,limits).error==ApportionError::insufficient_capacity);
    }
}
}
int main() {
    CHECK(apportion(0,{}).accepted());
    CHECK(apportion(1,{}).error==ApportionError::insufficient_capacity);
    auto bad=apportion(0,Limits{{1,4,1}});
    CHECK(!bad.accepted() && bad.error==ApportionError::invalid_bounds && bad.units.empty());
    CHECK(apportion(1,Limits{{0,1,20},{0,0,5}}).units==Units{1,0});
    CHECK(apportion(2,Limits{{0,1,20},{0,0,5}}).units.empty());
    CHECK(apportion(5,Limits(3)).units==Units{2,2,1});
    CHECK(apportion(18,Limits{{9,1,3},{3,0,6},{2,1,14},{0,3,7}}).units==Units{3,6,6,3});
    CHECK(apportion(UINT32_MAX,Limits{{UINT32_MAX},{UINT32_MAX}}).units==
        Units{2147483648u,2147483647u});
    CHECK(apportion(UINT32_MAX,Limits{{1,0,1},{UINT32_MAX,0,1},{UINT32_MAX}}).units==
        Units{1,1,UINT32_MAX-2});
    CHECK(apportion(UINT32_MAX,Limits(3,{UINT32_MAX})).units==
        Units{1431655765u,1431655765u,1431655765u});
    CHECK(apportion(UINT32_MAX,Limits{{0,UINT32_MAX},{1,UINT32_MAX}}).error==
        ApportionError::insufficient_total);
    random_cases();
}
