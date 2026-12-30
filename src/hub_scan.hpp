#pragma once
#include <cstdint>

namespace meridian::detail {
using HubScan=std::uint32_t (*)(const std::uint32_t*,const std::uint32_t*,std::uint32_t,
                               std::uint32_t,std::uint32_t) noexcept;
struct HubScans {
    HubScan scalar,sse2,avx2;
    HubScan select() const noexcept {return avx2?avx2:sse2?sse2:scalar;}
};
// Never expose an unavailable ISA, including when the CPU has AVX2 but
// the host OS does not preserve YMM state.
HubScans hub_scans() noexcept;
} // namespace meridian::detail
