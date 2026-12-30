#include <meridian/surface_layer.hpp>
#include <array>

int main() {
    using namespace meridian::planet;
    // Select a 200-metre radius crossing a seam at 4 m nominal resolution.
    const Vec center{1,0,1};
    std::vector<Cell> brush;
    if (!cover_cap(center,200./6'371'000,22,4096,brush)) return 1;
    std::vector<LayerWrite> writes;
    for (auto c:brush) writes.push_back({c,3});
    const auto district=SurfaceLayer{}.painted(writes);
    if (district.at(center)!=3) return 2;
    const auto site=Cell::locate(center,22);
    auto cleared=district.painted(std::array{LayerWrite{site,0}});
    auto invalid=cleared.changes_from(district);
    if (!invalid.intersects(site) || !invalid.intersects(site.parent())) return 3;
    if (cleared.at(center) || district.at(center)!=3) return 4;
    auto saved=cleared.snapshot();
    auto restored=SurfaceLayer::from_runs(saved);
    if (restored.changes_from(cleared).ranges()) return 5;
    return 0;
}
