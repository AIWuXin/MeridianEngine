#include <meridian/event_order.hpp>
#include <algorithm>
#include <array>
#include <cstdint>

int main() {
    using meridian::Event;
    using meridian::order_events;
    if (!order_events({})) return 1;
    const std::array<Event, 5> ordered{{
        {0, 4, 2, 3, 4}, {1, 1, 2, 4, 3}, {1, 1, 2, 5, 2},
        {1, 1, 3, 0, 1}, {1, 2, 0, 0, 0}
    }};
    auto shuffled = ordered;
    do {
        auto batch = shuffled;
        if (!order_events(batch)) return 2;
        for (std::size_t i = 0; i < ordered.size(); ++i) {
            if (batch[i].payload != ordered[i].payload) return 3;
        }
    } while (std::next_permutation(shuffled.begin(), shuffled.end(),
        [](const Event& a, const Event& b) { return a.payload > b.payload; }));
    auto duplicate = ordered;
    duplicate.back() = ordered.front();
    duplicate.back().payload = 99;
    if (order_events(duplicate)) return 4;
    return 0;
}
