#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace meridian {

// Allocate an integer total among bounded recipients. Reserve minimum
// units first. Distribute the remainder proportionally by weight, cap
// saturated recipients, then round by largest fractional remainder.
// Equal remainders prefer lower input indices (use a stable input order).
// Zero weight receives exactly the minimum.
struct ShareLimit {
    std::uint32_t weight=1;
    std::uint32_t minimum=0;
    std::uint32_t maximum=UINT32_MAX;
    bool operator==(const ShareLimit&) const=default;
};
enum class ApportionError {
    none, too_many, invalid_bounds, insufficient_total, insufficient_capacity
};
struct Apportionment {
    ApportionError error=ApportionError::none;
    std::vector<std::uint32_t> units;
    [[nodiscard]] bool accepted() const noexcept {return error==ApportionError::none;}
};
// Pure, deterministic, O(n log n) time and O(n) auxiliary space. An
// infeasible request returns an empty vector with the indicated error.
// This is a fresh allocation. Raising the total can change earlier rounding
// choices. For irreversible grants allocate only a new, uncommitted pool.
[[nodiscard]] Apportionment apportion(std::uint32_t total,std::span<const ShareLimit> limits);
} // namespace meridian
