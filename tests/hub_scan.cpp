#include "check.hpp"
#include "../src/hub_scan.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <vector>

int main() {
    using U32=std::uint32_t;
    auto cpu=meridian::detail::hub_scans();
    CHECK(cpu.scalar && cpu.select());
    std::mt19937 rng(1701);
    U32 checks=0;
    for (U32 n=0;n<=525;++n) for (U32 s=0;s<16;++s) {
        std::vector<U32> x(n+s),y(n+15-s);
        auto a=x.data(),b=y.data();
        if (s) a+=s;
        if (s!=15) b+=15-s;
        const U32 mask=~((1u<<(1+s))-1);
        U32 best=(s%3)?0xc0000000u:static_cast<U32>(rng());
        auto expected=best;
        for (U32 i=0;i<n;++i) {
            a[i]=static_cast<U32>(rng());
            b[i]=static_cast<U32>(rng());
            if (s%4==1) a[i]=0xc0000000u;
            if (s%4==2) a[i]=b[i]=0xc0000000u;
            if (s%4==3) {a[i]&=0x3fffffffu;b[i]&=0x3fffffffu;}
            auto result=static_cast<U32>(std::uint64_t{a[i]}+(b[i]&mask));
            expected=std::min(expected,result);
        }
        for (auto kernel:{cpu.scalar,cpu.sse2,cpu.avx2}) if (kernel) {
            CHECK(kernel(a,b,n,mask,best)==expected);
            ++checks;
        }
    }
    std::printf("scan_checks=%u scalar=1 sse2=%d avx2=%d\n",checks,!!cpu.sse2,!!cpu.avx2);
}
