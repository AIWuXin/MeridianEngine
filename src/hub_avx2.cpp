// This translation unit alone is compiled with AVX2 enabled.
#include "hub_scan.hpp"
#include <algorithm>
#include <bit>
#include <immintrin.h>

namespace meridian::detail {
using U32=std::uint32_t;
U32 scan_avx2(const U32* a,const U32* b,U32 n,U32 mask,U32 best) noexcept {
    if (n>=8) {
        const auto keep=_mm256_set1_epi32(std::bit_cast<std::int32_t>(mask));
        const auto pair=[&](U32 i) {
            const auto x=_mm256_loadu_si256(reinterpret_cast<const __m256i*>(a+i));
            const auto y=_mm256_loadu_si256(reinterpret_cast<const __m256i*>(b+i));
            return _mm256_add_epi32(x,_mm256_and_si256(y,keep));
        };
        auto x=pair(0);
        auto y=_mm256_set1_epi32(-1);
        U32 k=8;
        while (n-k>=16) {
            x=_mm256_min_epu32(x,pair(k));
            y=_mm256_min_epu32(y,pair(k+8));
            k+=16;
        }
        if (n-k>=8) {
            y=_mm256_min_epu32(y,pair(k));
            k+=8;
        }
        // Any tail can be read as an overlapping final window: minimum
        // is idempotent. Never read beyond the shorter ancestor row.
        if (n!=k) x=_mm256_min_epu32(x,pair(n-8));
        x=_mm256_min_epu32(x,y);
        auto v=_mm_min_epu32(_mm256_castsi256_si128(x),_mm256_extracti128_si256(x,1));
        v=_mm_min_epu32(v,_mm_shuffle_epi32(v,0x4e));
        v=_mm_min_epu32(v,_mm_shuffle_epi32(v,0xb1));
        return std::min(best,static_cast<U32>(_mm_cvtsi128_si32(v)));
    }
    for (U32 i=0;i<n;++i) best=std::min(best,a[i]+(b[i]&mask));
    return best;
}
} // namespace meridian::detail
