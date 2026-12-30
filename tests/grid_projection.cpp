#include "check.hpp"
#include <meridian/grid_projection.hpp>
#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <stdexcept>

using namespace meridian::planet;
namespace {
constexpr double radius=6'371'000.;
void basic() {
    const Frame origin;
    Camera camera(radius,{1920,1080});
    const IsoGrid grid;
    camera.set_zoom(grid.zoom_for(camera));
    const GridProjection projection(camera,origin);
    auto p=projection.project({4.5,1.5});
    CHECK(p.visible && std::abs(p.pixel.x-1056.)<1e-6 && std::abs(p.pixel.y-636.)<1e-6);
    const GridWindow world{{-2000,-2000},{2000,2000}};
    auto range=projection.window(world);
    CHECK(!range.empty() && range.first.x>=-65 && range.first.y>=-65 &&
        range.last.x<=65 && range.last.y<=65);
    CHECK(projection.window({}).empty());
    CHECK(projection.window({{80,80},{90,110}}).empty());
    CHECK(!projection.window({{80,80},{90,110}},{0,2500}).empty());
    CHECK(GridProjection(camera,Frame{{0,0,-1}}).window(world).empty());
    camera.set_zoom(17.);
    const GridProjection limb(camera,Frame{{1,0,0}});
    CHECK(limb.window(world)==world);
    THROWS_AS(std::invalid_argument,GridProjection(camera,origin,{0.}));
    THROWS_AS(std::invalid_argument,projection.project({1e20,0}));
    THROWS_AS(std::invalid_argument,projection.project({0,std::numeric_limits<double>::quiet_NaN()}));
    THROWS_AS(std::invalid_argument,projection.window({{INT32_MIN,0},{INT32_MAX,0}}));
    THROWS_AS(std::invalid_argument,projection.window(world,{1,-1}));
    CHECK(GridProjection(camera,origin,{1e-5}).window({{INT32_MIN,INT32_MIN},
        {INT32_MAX,INT32_MAX}})==GridWindow{{INT32_MIN,INT32_MIN},{INT32_MAX,INT32_MAX}});
}
void many_orbits() {
    std::mt19937 gen(95764);
    auto signed_unit=[&](){return gen()*(2./gen.max())-1.;};
    auto direction=[&](){return unit(Vec{signed_unit(),signed_unit(),signed_unit()});};
    unsigned inside=0,partial=0,empty=0;
    for (unsigned i=0;i<1400;++i) {
        const auto n=i%8==0?Vec{0,1,0}:direction();
        Frame site(n,direction());
        IsoGrid grid{std::array{.5,4.,25.,1000.,2000.}[i%5]};
        GridWindow domain{{-2800,-1300},{3280,1300}};
        const Point margin{double(i%6)*32,double(i%7)*26};
        const auto focus=i%3?site.surface(grid.offset({signed_unit()*400,signed_unit()*400}),radius)
            :direction();
        const Viewport size=i%2?Viewport{3840,2160}:Viewport{680,980};
        Camera cam(radius,size,{},Frame{focus,direction()});
        cam.set_zoom(static_cast<double>(i%201)*.09-.5);
        const GridProjection probe(cam,site,grid);
        auto w=probe.window(domain,margin);
        if (w.empty()) ++empty;
        else if (w!=domain) ++partial;
        for (int j=0;j<200;++j) {
            Point q{240.+3040.*signed_unit(),1300.*signed_unit()};
            if (j<4) q={j&1?-2800.:3280.,j&2?-1300.:1300.};
            auto a=probe.project(q);
            auto b=cam.project(site.surface(grid.offset(q),radius));
            CHECK(std::abs(a.facing-b.facing)<1e-13);
            CHECK(std::hypot(a.pixel.x-b.pixel.x,a.pixel.y-b.pixel.y)<3e-6);
            if (b.facing>=0 && b.pixel.x>=-margin.x && b.pixel.y>=-margin.y &&
                    b.pixel.x<size.width+margin.x && b.pixel.y<size.height+margin.y) {
                ++inside;
                CHECK(!w.empty() && q.x>=w.first.x && q.x<=w.last.x &&
                    q.y>=w.first.y && q.y<=w.last.y);
            }
        }
    }
    CHECK(inside>10000 && partial>200 && empty>80);
}
} // namespace
int main() {
    basic();
    many_orbits();
}
