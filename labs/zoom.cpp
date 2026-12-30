#include "metrics.hpp"
#include <meridian/tiles.hpp>

int main(int argc, char** argv) try {
    using namespace meridian::planet;
    using namespace lab;
    const auto count = argc > 1 ? number(argv[1],100,20000) : 2400;
    const auto slots = argc > 2 ? number(argv[2],6,65536) : 2048;
    const auto issue = argc > 3 ? number(argv[3],1,128) : 12;
    Camera c(6'371'000,{1920,1080},{},Frame{{1,1,1}});
    TileBudget budget;
    budget.slots = slots;
    Tiles map(budget);
    Samples frames;
    std::uint64_t fallback_frames = 0, limited_frames = 0, peak_draws = 0;
    double drift = 0;
    const Point point{1010.5,608.2};
    c.set_zoom(c.lens().min_zoom);
    const auto anchor = *c.pick(point);
    for (unsigned i = 0; i < count; ++i) {
        Stopwatch t;
        const auto path = .5-.5*std::cos(25.132741228718345*i/(count-1));
        const auto z = c.lens().min_zoom + (c.lens().max_zoom-c.lens().min_zoom)*path;
        require(c.zoom_at(z,point), "lost ground");
        auto batch = map.plan(c,issue);
        for (auto ticket : batch) require(map.complete(ticket).has_value(), "lost slot");
        frames.add(t.ms());
        auto s = map.stats();
        require(s.draws > 0, "empty frame");
        peak_draws = std::max<std::uint64_t>(peak_draws,s.draws);
        fallback_frames += (s.fallbacks > 0);
        limited_frames += (s.budget_limited > 0);
        const auto offset = c.project(anchor).pixel-point;
        drift = std::max(drift,std::hypot(offset.x,offset.y));
    }
    const auto s = map.stats();
    frames.print("camera_and_planner_cpu");
    std::cout << "frames=" << count << " slot_limit=" << slots << " loads_per_frame=" << issue
              << " peak_draws=" << peak_draws << " fallback_frames=" << fallback_frames
              << " limited_frames=" << limited_frames << " loaded=" << s.loaded
              << " evicted=" << s.evicted << " max_cursor_drift_px=" << drift << '\n';
    memory();
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
