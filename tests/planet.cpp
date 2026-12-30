#include "check.hpp"
#include <meridian/planet.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <stdexcept>

using namespace meridian::planet;
constexpr double R = 6'371'000;
constexpr std::array sides{Side::west,Side::east,Side::south,Side::north};
double distance(Point a, Point b) { return std::hypot(a.x-b.x,a.y-b.y); }

void check_cell(Cell c) {
    CHECK(c.valid() && Cell::from_key(c.key()) == c);
    CHECK(Cell::locate(c.sample(),c.level) == c);
    CHECK(c.solid_angle() > 0.);
    if (c.level < 28) {
        double sum = 0;
        for (auto child : c.children()) {
            CHECK(child.parent() == c);
            sum += child.solid_angle();
        }
        CHECK(std::abs(sum-c.solid_angle()) < 1e-13);
    }
    for (auto side : sides) {
        auto n = c.adjacent(side);
        CHECK(n != c && n.valid());
        unsigned back = 0;
        for (auto direction : sides) if (n.adjacent(direction) == c) ++back;
        CHECK(back == 1);
        unsigned shared = 0;
        for (int a = 0; a < 4; ++a) {
            auto p = c.sample(a&1,a>>1);
            for (int b = 0; b < 4; ++b) {
                auto q = n.sample(b&1,b>>1);
                if (length(p-q) < 1e-15) ++shared;
            }
        }
        CHECK(shared == 2);
    }
}
void cube() {
    for (std::uint8_t level = 0; level <= 5; ++level) {
        double sum = 0;
        for (unsigned f = 0; f < 6; ++f)
            for (unsigned x = 0; x < (1u<<level); ++x)
                for (unsigned y = 0; y < (1u<<level); ++y) {
                    Cell c{static_cast<Face>(f),level,x,y};
                    check_cell(c);
                    sum += c.solid_angle();
                }
        CHECK(std::abs(sum-4*std::numbers::pi) < 2e-12);
    }
    for (unsigned f = 0; f < 6; ++f)
        for (auto x : {0u,(1u<<28)-1})
            for (auto y : {0u,(1u<<28)-1}) check_cell({static_cast<Face>(f),28,x,y});
    THROWS_AS(std::invalid_argument, Cell::from_key(UINT64_MAX));
    THROWS_AS(std::invalid_argument, Cell{}.parent());
    THROWS_AS(std::invalid_argument, Cell::locate({},4));
    THROWS_AS(std::invalid_argument, Cell::locate({1,0,0},29));
}

void projection() {
    IsoGrid grid;
    Camera camera(R,{1920,1080});
    camera.set_zoom(grid.zoom_for(camera));
    CHECK(camera.compression() == .5);
    auto base = camera.frame();
    auto corner = [&](Point tile) {
        return camera.project(base.surface(grid.offset(tile),R)).pixel;
    };
    CHECK(distance(corner({1,0}),{992,556}) < 1e-7);
    CHECK(distance(corner({0,1}),{928,556}) < 1e-7);
    CHECK(distance(corner({1,1}),{960,572}) < 1e-7);
    {
        auto resized=camera;
        const auto original=resized.pixels_per_metre();
        const auto home=grid.anchor(base,R,{7,-2});
        // Include a switch to a portrait display, odd extents, and 8K.
        for (int repeat=0;repeat<100;++repeat)
            for (Viewport v:std::array<Viewport,6>{{{1280,720},{3840,2160},{901,543},
                                      {720,1280},{7680,4320},{1920,1080}}}) {
                CHECK(resized.resize_keep_scale(v));
                CHECK(resized.viewport().width==v.width && resized.viewport().height==v.height);
                CHECK(resized.frame().center()==base.center() && resized.compression()==.5);
                CHECK(std::abs(resized.pixels_per_metre()-original)<1e-10);
                auto point=resized.project(home).pixel;
                CHECK(distance(point,resized.center()+Point{288,80})<1e-6);
                CHECK(grid.pick(resized,base,point)==(GridPoint{7,-2}));
            }
        THROWS_AS(std::invalid_argument,resized.resize_keep_scale({0,700}));
        CHECK(resized.viewport().width==1920 && resized.viewport().height==1080);
        CHECK(!resized.resize_keep_scale({40,60}));
        CHECK(resized.zoom()==resized.lens().min_zoom && resized.viewport().width==40);
        resized.set_zoom(resized.lens().max_zoom);
        CHECK(!resized.resize_keep_scale({640,480}));
        CHECK(resized.zoom()==resized.lens().max_zoom);
        const auto span=resized.span();
        resized.resize({1600,900});
        CHECK(resized.span()==span && resized.compression()==1.);
    }
    CHECK(!camera.project(-base.center()).visible);
    CHECK(camera.project(base.center(),1).pixel.y < 540);
    for (auto grid_point : {Point{.5,.5},Point{-20,1},Point{112,33}})
        CHECK(distance(grid.coordinates(grid.offset(grid_point)),grid_point) < 1e-10);

    double max_error = 0, max_return = 0;
    for (Vec dir : {Vec{0,0,1}, Vec{0,1,0}, Vec{0,-1,0}, Vec{-1,1,-1}, Vec{1,1,1},
                    Vec{.01,1,.04}, Vec{.2,-.5,.2}}) {
        Frame frame(dir);
        CHECK(!frame.local(-frame.center(),R));
        for (Point offset : {Point{.01,.03},Point{-4000,4000},Point{6e6,-2e6}}) {
            auto back = frame.local(frame.surface(offset,R),R);
            CHECK(back && distance(*back,offset) < 1e-7);
        }
        Camera v(R,{1920,1080},{},frame);
        v.set_zoom(v.lens().min_zoom);
        Point lock{1031.125,675.532};
        const auto target = *v.pick(lock);
        for (int cycle = 0; cycle < 10; ++cycle) {
            for (int i = 0; i <= 1024; ++i) {
                const auto z = v.lens().min_zoom + (v.lens().max_zoom-v.lens().min_zoom)
                    * (1.-std::abs(i-512)/512.);
                CHECK(v.zoom_at(z,lock));
                max_error = std::max(max_error,distance(v.project(target).pixel,lock));
                for (Point pixel : {Point{0,0},Point{1500,800},Point{949.369,400.125}})
                    if (auto p = v.pick(pixel))
                        CHECK(distance(v.project(*p).pixel,pixel) < 1e-5);
            }
            max_return = std::max(max_return,distance(v.project(frame.center()).pixel,v.center()));
        }
        CHECK(v.drag(lock,{1100,700}));
        CHECK(distance(v.project(target).pixel,{1100,700}) < .001);
        v.set_zoom(100);
        CHECK(v.zoom() == v.lens().max_zoom && v.compression() == 1.);
        CHECK(!v.pick({0,0}));
        CHECK(!v.zoom_at(0,{0,0}));
        v.resize({360,720});
        CHECK(v.center().x == 180 && v.center().y == 360);
        const auto initial = v.frame().center();
        for (int j = 0; j < 1440; ++j) v.orbit({0,1,0},std::numbers::pi/90);
        CHECK(distance(v.project(initial).pixel,v.center()) < .001);
    }
    std::printf("camera samples=71750 cursor_max_px=%.9f roundtrip_max_px=%.9f\n",
        max_error,max_return);
    CHECK(max_error < .001 && max_return < .001);
    for (Vec target : {Vec{0,0,-1},Vec{0,0,1},Vec{0,1,0},Vec{1,1,1}}) {
        const auto end = Frame(target).rotated(target,1.7);
        Flight flight(camera,end,-.8);
        auto copy = camera;
        auto previous = copy.frame().center();
        double zoom = copy.zoom();
        for (int i=0;i<=1000;++i) {
            flight.sample(copy,i/1000.);
            CHECK(angle(copy.frame().center(),previous)<.08);
            CHECK(std::abs(copy.zoom()-zoom)<.12);
            previous = copy.frame().center();
            zoom = copy.zoom();
        }
        CHECK(angle(end.up(),copy.frame().up())<1e-13);
        CHECK(angle(end.center(),copy.frame().center())<1e-13);
        flight.sample(copy,0);
        CHECK(copy.zoom()==camera.zoom() && copy.frame().center()==camera.frame().center());
    }
    THROWS_AS(std::invalid_argument, camera.resize({0,0}));
    THROWS_AS(std::invalid_argument, Camera(-1,{1920,1080}));
}
void address() {
    const IsoGrid grid{4.};
    for (auto axis:{Vec{0,1,0},Vec{0,-1,0},Vec{1,1,1},Vec{-1,1,-1},Vec{1,0,0}}) {
        Frame f(axis);
        Camera c(6'371'000,{1920,1080},{},f);
        for (auto z:{-.5,1.,4.,8.5,12.,17.7}) {
            c.set_zoom(z);
            for (GridPoint p:{GridPoint{-19,-31},GridPoint{10,0},GridPoint{0,0},GridPoint{29,-2}}) {
                for (auto w:{1u,2u,5u,10u}) for (auto h:{1u,3u,4u}) {
                    auto at=grid.anchor(f,c.radius(),p,w,h);
                    CHECK(grid.pick(c,f,c.project(at).pixel,w,h)==p);
                }
            }
            CHECK(grid.pick(c,f,c.center(),2,2)==GridPoint{0,0});
        }
        CHECK(!grid.pick(c,f,{0,0}));
        CHECK(!grid.pick(c,Frame{-axis},c.center()));
        THROWS_AS(std::invalid_argument,grid.pick(c,f,c.center(),0,3));
        THROWS_AS(std::invalid_argument,grid.anchor(f,c.radius(),{INT32_MAX,0},2,1));
        CHECK(!IsoGrid{1e-8}.pick(c,f,{c.center().x+1.,c.center().y}));
    }
}
int main() { cube(); projection(); address(); }
