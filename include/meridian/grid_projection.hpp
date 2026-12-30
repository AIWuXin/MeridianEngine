#pragma once
#include <meridian/planet.hpp>

namespace meridian::planet {
// Inclusive coordinates of integer cell centers. Ignoring the last row
// would lose footprints crossing the right or bottom edge of the query.
struct GridWindow {
    GridPoint first{0,0},last{-1,-1};
    [[nodiscard]] bool empty() const noexcept {
        return first.x>last.x || first.y>last.y;
    }
    bool operator==(const GridWindow&) const = default;
};

// One camera, one tangent grid, one frame. Precompute the change of basis
// once. Project fractional footprint centers as well as integer addresses.
// No dependency on the simulation's choice of spatial index.
class GridProjection {
public:
    GridProjection(const Camera& camera,const Frame& origin,IsoGrid grid={});
    [[nodiscard]] Projected project(Point address) const;
    // Conservative bounds for all projected points on the front hemisphere
    // in the viewport, expanded by non-negative screen-pixel margins per
    // axis (sprite overhang). Corners must be short of the antipode.
    [[nodiscard]] GridWindow window(GridWindow domain,Point margin={}) const;
private:
    Viewport viewport_;
    Point center_,base_,dx_,dy_,scale_;
    double step_,z_,zx_,zy_;
};
} // namespace meridian::planet
