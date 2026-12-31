#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif
#if defined(MERIDIAN_SEAT_AVX2) && defined(_MSC_VER)
#include <intrin.h>
#endif

namespace lab::allocation {
// Keep a resource's worst 32-way group leaders together. A replacement
// touches one child row and the leader row, independent of its priority.
struct SeatBlock {
    using U32=std::uint32_t;
    static constexpr U32 width=32,heads=40;
    static constexpr U32 storage(U32 seats) noexcept {
        return heads+((seats+width-1)/width)*width;
    }
    static bool wide() noexcept {
#if defined(MERIDIAN_SEAT_AVX2) && defined(_MSC_VER)
        static const bool available=[] {
            int words[4]{};
            __cpuid(words,0);
            if (words[0]<7) return false;
            __cpuidex(words,1,0);
            constexpr int flags=(1<<27)|(1<<28);
            if ((words[2]&flags)!=flags || (_xgetbv(0)&6)!=6) return false;
            __cpuidex(words,7,0);
            return (words[1]&(1<<5))!=0;
        }();
        return available;
#elif defined(MERIDIAN_SEAT_AVX2)
        return __builtin_cpu_supports("avx2");
#else
        return false;
#endif
    }
#if defined(MERIDIAN_SEAT_AVX2)
    static void replace_wide(U32* base,U32 key,U32& worst,U32& group) noexcept;
    static void replace_separate(U32* front,U32* row,U32 quota,U32 key,U32& worst,U32& group) noexcept;
    static void replace_detached(U32* front,U32* row,U32 quota,U32 key,U32& worst,U32& group) noexcept;
#endif
    static constexpr bool vectorized() noexcept {
#if defined(__SSE2__) || defined(_M_X64)
        return true;
#else
        return false;
#endif
    }
    template<U32 size,bool simd>
    static U32 maximum(const U32* values) noexcept {
#if defined(__SSE2__) || defined(_M_X64)
        if constexpr (simd) {
            static_assert(size%8==0);
            const auto sign=_mm_set1_epi32(INT32_MIN);
            auto read=[&](U32 i) {
                return _mm_xor_si128(sign,_mm_loadu_si128(reinterpret_cast<const __m128i*>(values+i)));
            };
            auto larger=[](__m128i a,__m128i b) {
                return _mm_xor_si128(a,_mm_and_si128(_mm_xor_si128(a,b),_mm_cmpgt_epi32(b,a)));
            };
            auto x=read(0),y=read(4);
            for (U32 i=8;i<size;i+=8) {
                x=larger(x,read(i));
                y=larger(y,read(i+4));
            }
            auto v=larger(x,y);
            v=larger(v,_mm_shuffle_epi32(v,0x4e));
            v=larger(v,_mm_shuffle_epi32(v,0xb1));
            return static_cast<U32>(_mm_cvtsi128_si32(_mm_xor_si128(v,sign)));
        }
#endif
        return *std::max_element(values,values+size);
    }
    template<U32 size,bool simd>
    static U32 locate(const U32* values,U32 key) noexcept {
#if defined(__SSE2__) || defined(_M_X64)
        if constexpr (simd) {
            static_assert(size%4==0);
            const auto wanted=_mm_set1_epi32(std::bit_cast<std::int32_t>(key));
            for (U32 i=0;i<size;i+=4) {
                const auto v=_mm_loadu_si128(reinterpret_cast<const __m128i*>(values+i));
                const auto mask=static_cast<U32>(_mm_movemask_ps(_mm_castsi128_ps(_mm_cmpeq_epi32(v,wanted))));
                if (mask) return i+std::countr_zero(mask);
            }
        }
#endif
        return static_cast<U32>(std::find(values,values+size,key)-values);
    }
    // All vacancies are zero. There is only one possible zero rank in
    // the entire input. A full resource has >=500 distinct holders so
    // neither a vacant child nor a vacant leader can decide its cutoff.
    static void insert(U32* base,U32* leaves,U32 slot,U32 key,U32& worst,U32& group) noexcept {
        const auto index=slot/width,offset=slot%width;
        auto& head=base[index];
        if (offset) leaves[index*width+offset]=std::min(head,key);
        head=std::max(head,key);
        if (key>worst) {worst=key;group=index;}
    }
    template<bool simd>
    static void replace(U32* base,U32 key,U32& worst,U32& group) noexcept {
        auto* row=base+heads+group*width;
        const auto child=maximum<width,simd>(row);
        if (child>key) {
            row[locate<width,simd>(row,child)]=key;
            base[group]=child;
        } else base[group]=key;
        worst=maximum<heads,simd>(base);
        group=locate<heads,simd>(base,worst);
    }
};
} // namespace lab::allocation
