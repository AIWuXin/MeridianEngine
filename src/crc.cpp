#include <meridian/archive.hpp>
#include <array>
#include <cstring>

#if (defined(_M_X64) || defined(__x86_64__)) && !defined(MERIDIAN_PORTABLE_CRC)
#include <nmmintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#define MERIDIAN_CRC_X64
#endif

namespace meridian {
namespace {
constexpr auto table = [] {
    std::array<std::uint32_t, 256> values{};
    for (std::uint32_t i = 0; i < 256; ++i) {
        auto crc = i;
        for (int k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ ((crc & 1u) ? 0x82f63b78u : 0u);
        values[i] = crc;
    }
    return values;
}();

#ifdef MERIDIAN_CRC_X64
bool supported() noexcept {
#if defined(_MSC_VER)
    int regs[4]{};
    __cpuid(regs, 1);
    return (regs[2] & (1 << 20)) != 0;
#else
    return __builtin_cpu_supports("sse4.2");
#endif
}
// clang-cl also defines _MSC_VER but requires an explicit per-function target.
#if defined(__clang__) || defined(__GNUC__)
__attribute__((target("sse4.2")))
#endif
std::uint32_t accelerated(std::span<const std::byte> bytes, std::uint32_t crc) noexcept {
    const auto* ptr = bytes.data();
    auto n = bytes.size();
    std::uint64_t state = crc;
    while (n >= 8) {
        std::uint64_t word;
        std::memcpy(&word, ptr, 8);
        state = _mm_crc32_u64(state, word);
        ptr += 8;
        n -= 8;
    }
    crc = static_cast<std::uint32_t>(state);
    while (n--) crc = _mm_crc32_u8(crc, static_cast<unsigned char>(*ptr++));
    return crc;
}
#endif
}

std::uint32_t crc32c(std::span<const std::byte> bytes, std::uint32_t previous) noexcept {
    auto result = ~previous;
#ifdef MERIDIAN_CRC_X64
    static const bool use_hw = supported();
    if (use_hw) return ~accelerated(bytes, result);
#endif
    for (auto b : bytes)
        result = table[(result ^ static_cast<unsigned char>(b)) & 255] ^ (result >> 8);
    return ~result;
}
} // namespace meridian
