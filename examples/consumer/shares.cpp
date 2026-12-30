#include <meridian/apportion.hpp>
#include <array>
#include <vector>

int main() {
    // Twenty crates. The first store has little room and the last store
    // only gets its guaranteed allocation. Reassign the first store's
    // excess to the two remaining stores with weights 3 and 2.
    using meridian::ShareLimit;
    constexpr std::array stores{ShareLimit{9,1,3},ShareLimit{3,0,20},
        ShareLimit{2,1,14},ShareLimit{0,3,7}};
    const auto plan=meridian::apportion(20,stores);
    if (!plan.accepted() || plan.units!=std::vector<std::uint32_t>{3,8,6,3}) return 1;
    if (meridian::apportion(4,stores).error!=meridian::ApportionError::insufficient_total) return 2;
    return 0;
}
