#include <meridian/archive.hpp>
#include <meridian/access.hpp>
#include <meridian/flood.hpp>
#include <meridian/clusters.hpp>
#include <meridian/transit.hpp>
#ifdef CONSUMER_D3D11
#include <meridian/d3d11.hpp>
#endif
#include <array>
#include <meridian/pixels.hpp>
#include <meridian/planet.hpp>
#include <meridian/site_plan.hpp>
#include <cmath>
#include <iostream>
#include <sstream>

// A separate program compiled only against the installed libraries.
// The caller supplies the planet radius, grid pitch, lot size and catalogue id.
int main() {
    using namespace meridian;
    constexpr double radius=3'100'000.;
    const planet::Frame origin({1.,.3,-.7});
    planet::Camera camera(radius,{1280,720},{},origin);
    const planet::IsoGrid grid{4.};
    const planet::GridPoint address{-4,2};
    camera.set_zoom(grid.zoom_for(camera,64));
    const auto anchor=grid.anchor(origin,radius,address,2,2);
    const auto pixel=camera.project(anchor);
    if (!pixel.visible) return 1;
    const auto cell=grid.pick(camera,origin,pixel.pixel,2,2);
    if (!cell || cell->x!=address.x || cell->y!=address.y) return 2;

    constexpr std::uint64_t baseline=101;
    SitePlan site(baseline);
    const SiteEdit change{std::nullopt,SiteRecord{{1,cell->x,cell->y,2,2},7}};
    if (!site.apply(std::span{&change,1}).accepted()) return 3;
    std::stringstream bytes;
    ArchiveWriter writer(bytes,{1,baseline,0},ArchivePacking::compact);
    site.patch().write(writer,1);
    writer.finish();
    ArchiveReader reader(bytes);
    auto patch=SitePatch::read(reader,1,128);
    reader.finish();
    SitePlan copy(baseline);
    if (!copy.restore(patch) || copy.records()!=site.records()) return 4;

    pixels::Batch batch;
    batch.begin(1280,720);
    batch.add({{{0,0,32,16},16,8},{0,0,1},static_cast<float>(pixel.pixel.x),
               static_cast<float>(pixel.pixel.y),2,2});
    auto draw=batch.finish();
    if (draw.size()!=1 || draw.front().width!=64 || draw.front().height!=32) return 5;
    const auto near=camera.zoom();
    camera.set_zoom(17.7);
    if (!camera.project(anchor).visible) return 6;
    camera.set_zoom(near);
    auto p=camera.project(anchor).pixel;
    if (std::hypot(p.x-pixel.pixel.x,p.y-pixel.pixel.y)>1e-6) return 7;
    // An application can preserve the physical texels while resizing a
    // ground view, and switch to preserving geographic span in orbit.
    const auto scale=camera.pixels_per_metre();
    if (!camera.resize_keep_scale({3840,2160}) ||
            std::abs(camera.pixels_per_metre()-scale)>1e-9 ||
            grid.pick(camera,origin,camera.project(anchor).pixel,2,2)!=address) return 16;
    camera.set_zoom(camera.lens().max_zoom);
    const auto span=camera.span();
    camera.resize({1280,720});
    if (camera.span()!=span || camera.pick({0,0})) return 17;
    // The same grid can drive a coastal flood query and a walking map.
    const auto lattice=planet::Lattice::rectangle(5,1);
    planet::FloodMap sea(lattice,std::array<planet::Elevation,5>{-2,0,4,-1,5},
                         std::array<planet::CellIndex,1>{0});
    if (sea.wet(3,3) || !sea.wet(3,4)) return 8;
    std::vector<planet::TravelCell> cells(5);
    cells[0].terminal=cells[4].terminal=true;
    planet::AccessMap field(lattice,cells);
    if (field.labels()[2].terminal!=0) return 9;
    if (!field.apply(std::array{planet::TravelEdit{1,{1,false},{0,false}}}) ||
        field.labels()[2].terminal!=4) return 10;
    Transit trips(2,{{0,1,{2,1}}});
    if (!trips.submit({19,0,1}) || !trips.step().empty() || !trips.step().empty()) return 11;
    auto arrivals=trips.step();
    if (arrivals.size()!=1 || arrivals[0].id!=19 || arrivals[0].finish!=2) return 12;
    pixels::Clusters dots;
    dots.begin(12,7);
    if (dots.add(10,10,501)!=0 || dots.add(12,12,502)!=0 || dots.groups()[0].count!=2) return 13;
#ifdef CONSUMER_D3D11
    d3d11::Renderer device({{64,64},6,nullptr,d3d11::Device::software});
    device.begin(pixels::rgba(0x663322));
    auto frame=device.readback();
    if (frame.size()!=4096 || frame.front()!=pixels::rgba(0x663322)) return 14;
    const auto layer=device.bake({4,4},{});
    const std::array<pixels::Palette,1> banks{pixels::Palette{pixels::rgba(0x119977)}};
    device.palettes(banks);
    device.atlas(1,1,std::array<std::uint8_t,1>{0});
    d3d11::ScreenDetail retained;
    const pixels::Instance sprite{0,0,64,64,{0,0,1,1},0,1};
    device.resolve_detail(retained,std::span{&sprite,1});
    const std::array<d3d11::LayerVertex,6> mesh{{
        {0,0,0,0},{64,0,1,0},{0,64,0,1},{0,64,0,1},{64,0,1,0},{64,64,1,1}}};
    device.begin(0);
    device.composite_resolved(layer,mesh,1,1,retained);
    if (device.stats().instances || retained.bytes()!=16384 ||
        device.readback().front()!=pixels::rgba(0x119977)) return 15;
#endif
    std::cout<<"Installed SDK passed: spherical plot, 2x sprites, compact save, flood, access, transit\n";
}
