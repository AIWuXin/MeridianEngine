#include "hub_scan.hpp"
#include <algorithm>
#include <array>
#include <bit>
#if defined(MERIDIAN_ROUTE_SIMD) && (defined(__SSE2__) || defined(_M_X64))
#define MERIDIAN_HUB_SSE2
#include <emmintrin.h>
#endif
#if defined(MERIDIAN_HUB_AVX2) && defined(_MSC_VER)
#include <intrin.h>
#endif

namespace meridian::detail {
using U32=std::uint32_t;
#if defined(MERIDIAN_HUB_AVX2)
U32 scan_avx2(const U32*,const U32*,U32,U32,U32) noexcept;
#endif
namespace {
U32 scan_scalar(const U32* a,const U32* b,U32 n,U32 mask,U32 best) noexcept {
    for (U32 i=0;i<n;++i) best=std::min(best,a[i]+(b[i]&mask));
    return best;
}
#ifdef MERIDIAN_HUB_SSE2
U32 scan_sse2(const U32* a,const U32* b,U32 n,U32 mask,U32 best) noexcept {
    if (n>=8) {
        // Flip the sign bit once per candidate so SSE2 signed comparisons
        // implement unsigned minima. Two independent reduction chains.
        const auto sign=_mm_set1_epi32(INT32_MIN);
        const auto keep=_mm_set1_epi32(std::bit_cast<std::int32_t>(mask));
        const auto minimum=[](__m128i x,__m128i y) {
            return _mm_xor_si128(x,_mm_and_si128(_mm_xor_si128(x,y),_mm_cmpgt_epi32(x,y)));
        };
        const auto pair=[&](U32 i) {
            auto x=_mm_loadu_si128(reinterpret_cast<const __m128i*>(a+i));
            auto y=_mm_loadu_si128(reinterpret_cast<const __m128i*>(b+i));
            return _mm_xor_si128(sign,_mm_add_epi32(x,_mm_and_si128(y,keep)));
        };
        auto x=pair(0),y=pair(4);
        U32 k=8;
        while (n-k>=8) {
            x=minimum(x,pair(k));
            y=minimum(y,pair(k+4));
            k+=8;
        }
        std::array<U32,4> lanes{};
        _mm_storeu_si128(reinterpret_cast<__m128i*>(lanes.data()),_mm_xor_si128(sign,minimum(x,y)));
        best=std::min(best,*std::min_element(lanes.begin(),lanes.end()));
        n-=k;a+=k;b+=k;
    }
    for (U32 i=0;i<n;++i) best=std::min(best,a[i]+(b[i]&mask));
    return best;
}
#endif
#if defined(MERIDIAN_HUB_AVX2)
bool avx2_available() noexcept {
#if defined(_MSC_VER)
    int info[4]{};
    __cpuid(info,0);
    if (info[0]<7) return false;
    __cpuidex(info,1,0);
    constexpr int needed=(1<<27)|(1<<28);
    if ((info[2]&needed)!=needed || (_xgetbv(0)&6)!=6) return false;
    __cpuidex(info,7,0);
    return (info[1]&(1<<5))!=0;
#else
    return __builtin_cpu_supports("avx2");
#endif
}
#endif
}
HubScans hub_scans() noexcept {
    HubScans result{scan_scalar,nullptr,nullptr};
#ifdef MERIDIAN_HUB_SSE2
    result.sse2=scan_sse2;
#endif
#if defined(MERIDIAN_HUB_AVX2)
    if (avx2_available()) result.avx2=scan_avx2;
#endif
    return result;
}
} // namespace meridian::detail
