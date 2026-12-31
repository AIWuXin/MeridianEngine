#include "seat_block.hpp"
#include <immintrin.h>

namespace lab::allocation {
namespace {
using U32=SeatBlock::U32;
struct Winner { U32 rank,position; };

// Compute the unsigned maximum and its first position. Read exactly
// two, four or five vectors. Their padded tail is zero.
template<U32 n>
inline Winner maximum_index(const U32* values) noexcept {
    static_assert(n==16 || n==32 || n==40);
    __m256i row[n/8];
    for (U32 i=0;i<n/8;++i)
        row[i]=_mm256_loadu_si256(reinterpret_cast<const __m256i*>(values+8*i));
    auto v=_mm256_max_epu32(row[0],row[1]);
    if constexpr (n>=32) v=_mm256_max_epu32(v,_mm256_max_epu32(row[2],row[3]));
    if constexpr (n==40) v=_mm256_max_epu32(v,row[4]);
    auto best=_mm_max_epu32(_mm256_castsi256_si128(v),_mm256_extracti128_si256(v,1));
    best=_mm_max_epu32(best,_mm_shuffle_epi32(best,0x4e));
    best=_mm_max_epu32(best,_mm_shuffle_epi32(best,0xb1));
    const auto key=_mm256_broadcastd_epi32(best);
    std::uint64_t bits=0;
    for (U32 i=0;i<n/8;++i) {
        auto eq=_mm256_cmpeq_epi32(key,row[i]);
        const auto mask=static_cast<U32>(_mm256_movemask_ps(_mm256_castsi256_ps(eq)));
        bits|=static_cast<std::uint64_t>(mask)<<(8*i);
    }
    return {static_cast<U32>(_mm_cvtsi128_si32(best)),static_cast<U32>(std::countr_zero(bits))};
}
} // namespace

void SeatBlock::replace_wide(U32* base,U32 key,U32& worst,U32& group) noexcept {
    auto* row=base+heads+group*width;
    const auto child=maximum_index<width>(row);
    if (child.rank>key) {
        row[child.position]=key;
        base[group]=child.rank;
    } else base[group]=key;
    const auto top=maximum_index<heads>(base);
    worst=top.rank;
    group=top.position;
}

void SeatBlock::replace_separate(U32* front,U32* row,U32 quota,U32 key,U32& worst,U32& group) noexcept {
    const auto child=maximum_index<width>(row);
    if (child.rank>key) {
        row[child.position]=key;
        front[group]=child.rank;
    } else front[group]=key;
    // Quotas are immutable. Omitted suffix groups cannot contain seats.
    const auto top=quota<=16*width?maximum_index<16>(front):
                   quota<=32*width?maximum_index<32>(front):maximum_index<heads>(front);
    worst=top.rank;
    group=top.position;
}

// Once full, one leader lives only in the pool record. Its head is a
// vacant zero. Reduce the old leader's children and the other groups in
// parallel, without first writing a scalar into a vector about to be read.
// Distinct ranks and at least 500 filled seats make the vacancy harmless.
void SeatBlock::replace_detached(U32* front,U32* row,U32 quota,U32 key,U32& worst,U32& group) noexcept {
    const auto child=maximum_index<width>(row);
    const auto top=quota<=16*width?maximum_index<16>(front):
                   quota<=32*width?maximum_index<32>(front):maximum_index<heads>(front);
    if (child.rank>key) row[child.position]=key;
    const auto candidate=std::max(key,child.rank);
    if (candidate>=top.rank) {
        worst=candidate;
    } else {
        front[group]=candidate;
        front[top.position]=0;
        worst=top.rank;
        group=top.position;
    }
}
} // namespace lab::allocation
