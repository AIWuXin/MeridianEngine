#pragma once
// Procedural stress fixture, not part of the SDK. Values depend on spherical
// position only. LOD, time, camera motion and request order never enter here.
#include <meridian/planet.hpp>
#include <meridian/pixels.hpp>
#include <algorithm>
#include <cmath>
#include <span>

namespace lab::terrain {
using namespace meridian::planet;
using namespace meridian::pixels;
inline constexpr double radius = 6'371'000;
inline const Frame crossing_frame{{0.7513538765039591,0.6518658665382677,-0.10265595114160184}};
inline constexpr IsoGrid crossing_grid{16.};
inline Point crossing_offset(double i,double j) {
    return crossing_grid.offset({i-31.5,j-23.5});
}
inline constexpr Palette day{
    rgba(0x132c66),rgba(0x194381),rgba(0x1e659e),rgba(0x147fa9),
    rgba(0x0da5bb),rgba(0x49cdc6),rgba(0x97e2c9),rgba(0xffdfa4),
    rgba(0xc1d55f),rgba(0x89b653),rgba(0x568f4a),rgba(0x266b51),
    rgba(0x315457),rgba(0x887d78),rgba(0xdeba92),rgba(0xfff8d9)
};
inline double ramp(double a,double b,double x) noexcept {
    const auto t = std::clamp((x-a)/(b-a),0.,1.);
    return t*t*(3.-2.*t);
}
inline double lerp(double a,double b,double x) noexcept { return a+(b-a)*x; }
inline double lattice(int x,int y,int z=0) noexcept {
    auto n = static_cast<std::uint32_t>(x)*0x8da6b343u +
             static_cast<std::uint32_t>(y)*0xd8163841u +
             static_cast<std::uint32_t>(z)*0xa25d5743u + 0xcb1ab31fu;
    n = (n^(n>>15))*0xd168aaadu;
    n = (n^(n>>15))*0xaf723597u;
    return static_cast<double>(n>>8)*(2./16777216.)-1.;
}
inline double noise(double x,double y) noexcept {
    const auto a = std::floor(x),b = std::floor(y);
    int i = static_cast<int>(a), j = static_cast<int>(b);
    auto u = ramp(0,1,x-a), v = ramp(0,1,y-b);
    return lerp(lerp(lattice(i,j),lattice(i+1,j),u),
        lerp(lattice(i,j+1),lattice(i+1,j+1),u),v);
}
inline double coast(double x) noexcept {
    return 123 + 31*std::sin(x*.019)+16*std::sin(x*.033+1)+6*noise(x*.08,7);
}
inline double global(Vec p) noexcept {
    double u = 1.55*p.x+1.07*p.z+7.39;
    double v = 1.69*p.y-.95*p.z+8.75;
    u += .27*noise(3*v,p.z*5);
    v += .24*noise(4*u,p.z*6);
    double h = -.13;
    for (double a : {.67,.38,.22,.105,.054,.027,.013}) {
        h += a*noise(u,v);
        const double x = u*1.64-v*1.32+9.7;
        v = v*1.64+u*1.32;
        u = x;
    }
    return h + .07*p.y + .055*p.z;
}
inline double profile(double x, double y, double r) noexcept {
    double coastal = 0;
    if (r < 1400) {
        const auto d = y-coast(x);
        const auto detail = noise(.018*x,.018*y);
        // The shelf follows the shoreline rather than the bounds of a page.
        coastal = d<0 ? -.038*ramp(0.,28.,-d) + d*(.00018+.000043*detail) :
            .027*ramp(0.,18.,d)+.12*ramp(0.,230.,d)+.055*detail*ramp(10.,64.,d);
        if (r < 410) return coastal;
    }
    const auto t = std::log2(r*.75);
    const double octave = std::floor(t);
    auto band = [&](double size,double k) {
        double u = x/size, v = y/size;
        const double dx = k*97.34, dy = k*67.28;
        auto h = (y-128-.15*x)/(r+240)*.37;
        h += .51*noise(u*1.81+dx,v*1.81+dy);
        h += .23*noise(u*3.77+dy,v*3.77-dx);
        h += .119*noise(u*9.81-dx,v*9.81-dy);
        h += .078*noise(u*21.4+dx,v*21.4-dy);
        h += .047*noise(u*66-dy,v*66+dx);
        h += .022*noise(u*140+dy,v*140+dx);
        return h;
    };
    const auto size = std::exp2(octave);
    const auto inland = lerp(band(size,octave),band(size*2,octave+1),ramp(octave,octave+1.,t));
    const double blend = ramp(410.,1300.+140*noise(x*.008,y*.008),r);
    return lerp(coastal,inland,blend);
}
inline double blocks(double a) noexcept { return std::abs(a-5*std::round(a/5)); }
inline bool district(double x,double y) noexcept {
    return std::abs(x)+.32*std::abs(y-370)<443+42*noise(.005*x,.004*y) &&
        y>108 && y<624+72*noise(.009*x,.005*y);
}
// Coordinates in metres along and across the estuary. The channel is
// anchored to the same geodesic frame as the traffic grid and bridge art.
// It cuts into a naturally descending coastal plain. No circular patch,
// coastline replacement or dependence on camera level is needed.
struct Channel { double center,half_width; };
inline Channel river(double along) noexcept {
    const double d=std::abs(along);
    const double bends=2650*std::sin(along*.00011)+1180*std::sin(along*.00019)
        +345*std::sin(along*.00051)+930*noise(along*.00023,13);
    const double reach=ramp(384.,2100.,d);
    const double delta=ramp(19'000.,72'000.,along);
    const double center=ramp(384.,670.,d)*(34*std::sin(along*.009)
        +82*noise(along*.0028,42))+reach*(133*std::sin(along*.00115)+
        ramp(1100.,10'000.,d)*bends);
    const double width=5.76+ramp(384.,1'270.,d)*21.
        +ramp(1500.,13'000.,d)*(along>0?79.:26.)+delta*delta*1730.;
    return {center,width*(1.+.19*reach*noise(along*.00051,19)+.07*reach*noise(along*.0031,87))};
}
inline Point river_coordinates(Vec dir) noexcept {
    const auto local=crossing_frame.local(dir,radius);
    return local?crossing_grid.coordinates(*local)*crossing_grid.metres:Point{radius,0};
}
// Warped tidal flats break up the nearly linear broad-scale contour lines.
// Near the surveyed bed, preserve a dry valley up to its natural estuary.
inline double shelf(Point p,double h,double d2) noexcept {
    const double gain=(1.-ramp(.12,.3,std::abs(h)))*
        (1.-ramp(280'000.*280'000.,520'000.*520'000.,d2));
    if (gain<=0) return h;
    const double x=p.x+18'000*noise(p.x*.000017,p.y*.000017);
    const double y=p.y+12'000*noise(p.y*.000021,p.x*.000021);
    const double detail=.034*noise(x*.000023+15.,y*.000023-6.)
        +.021*noise(x*.000061,y*.000061)+.013*noise(p.x*.000116,p.y*.000116)
        +.006*noise(x*.00032,y*.00032)+.003*noise(p.x*.00065,p.y*.00065)
        +.0016*noise(p.x*.002,p.y*.002);
    double keep=1.;
    if (std::abs(p.x)<34'000) {
        const double lateral=std::abs(p.x-river(p.y).center);
        keep=ramp(1600.+ramp(51'000.,71'000.,p.y)*1430.,24'000.,lateral);
    }
    return h+gain*keep*detail;
}
inline double valley(Point p,double base) noexcept {
    if (std::abs(p.x)>17'000 || p.y < -150'000 || p.y>113'000) return base;
    const auto [center,width]=river(p.y);
    const double edge=std::abs(p.x-center)-width;
    if (edge>width*4+450.) return base;
    const double trim=ramp(-150'000.,-108'000.,p.y)*(1.-ramp(76'000.,113'000.,p.y));
    const double depth=.155-.061*std::clamp(p.y/88'000.,0.,1.);
    const double bed=edge<0 ? -depth*ramp(0.,width*.71,-edge) :
        .034*ramp(0.,width*.22,edge)+.043*ramp(0.,width,edge)
        +.27*ramp(0.,width*4+450.,edge);
    return lerp(base,std::min(base,bed),trim);
}
inline std::uint8_t banks(Point p) noexcept {
    const auto cell=p*(1./crossing_grid.metres);
    const double x = cell.x+31.5, y = cell.y+23.5;
    const auto across=std::abs(cell.x);
    if (across < .36) return across < .36*.72 ? 3 : 4;
    if (across < .395) return 7;
    const auto a=std::abs(x-std::round(x)),b=std::abs(y-std::round(y));
    const bool main = std::abs(y-24)<.23 || std::abs(y-8)<.2 || std::abs(y-40)<.2;
    if (main || std::min(a,b)<.115) return 7;
    if (std::min(a,b)<.17) return 14;
    return noise(x*.2,y*.2)>.2 ? 8 : 9;
}
inline double height(Vec dir,double x,double y,double r) noexcept {
    const bool local = dir.z > 0 && r < 2'800'000.;
    double h = local ? profile(x,y,r) : global(dir);
    if (local && r > 600'000)
        h = lerp(h,global(dir),ramp(600'000,2'800'000,r));
    const auto offset=dir-crossing_frame.center();
    const auto d2=dot(offset,offset)*radius*radius;
    if (d2 < 520'000.*520'000.) {
        const auto p=river_coordinates(dir);
        h=valley(p,shelf(p,h,d2));
    }
    return h;
}
inline std::uint8_t sample(Vec dir) noexcept {
    const auto region = dir-crossing_frame.center();
    const double d2 = dot(region,region)*radius*radius;
    if (d2 < 680.*680.) {
        const auto p=river_coordinates(dir);
        if (std::abs(p.x)<31.9*crossing_grid.metres && std::abs(p.y)<23.9*crossing_grid.metres)
            return banks(p);
    }
    const auto x = dir.x*radius, y = dir.y*radius;
    if (dir.z>0 && std::abs(x)<30 && std::abs(y)<22) return 4;
    const double r = std::sqrt(x*x+y*y);
    const bool local = dir.z > 0 && r < 2'800'000.;
    const double h = height(dir,x,y,r);
    if (local && r<860 && h>.018 && district(x,y)) {
        const double a = (x+y-436)/23., b = (y-x-436)/23.;
        double road = std::min(blocks(a),blocks(b));
        if (road < .20) return 7;
        if (road < .29) return 14;
        const double f = noise(.013*x,.013*y);
        if (f>.34) return 10;
        if (f<-.38) return 8;
        return 9;
    }
    if (std::abs(dir.y) > .965 + h*.05) return h > -.28 ? 15 : 2;
    if (h < -.56) return 0;
    if (h < -.38) return 1;
    if (h < -.21) return 2;
    if (h < -.09) return 3;
    if (h < -.035) return 4;
    if (h < -.011) return 5;
    if (h < 0) return 6;
    if (h < .021) return 7;
    const auto biome = noise(dir.x*64+dir.z*30,dir.y*90);
    if (h < .09) return 8;
    if (h < .205) return biome < -.55 ? 8 : 9;
    if (h < .39) return biome < -.43 ? 10 : 11;
    if (h < .49) return 12;
    if (h < .57) return 13;
    if (h < .64) return 14;
    return 15;
}

inline double land_noise(Vec d,double scale) noexcept {
    // A fixed planar projection collapses one tangent direction on a
    // great circle. Evaluate a continuous volume on the unit sphere instead.
    const auto p=d*(radius/scale);
    const auto i=static_cast<int>(std::floor(p.x));
    const auto j=static_cast<int>(std::floor(p.y));
    const auto k=static_cast<int>(std::floor(p.z));
    const auto u=ramp(0.,1.,p.x-i),v=ramp(0.,1.,p.y-j),w=ramp(0.,1.,p.z-k);
    auto slice=[&](int z) {
        return lerp(lerp(lattice(i,j,z),lattice(i+1,j,z),u),
                    lerp(lattice(i,j+1,z),lattice(i+1,j+1,z),u),v);
    };
    return 1.12*lerp(slice(k),slice(k+1),w);
}
// Material is authoritative. Detail modulates only the rendered index,
// never legal placement, geography, population, or area on the planet.
// A world-space octave enters only when there are several texels per wave.
inline std::uint8_t cover_color(Vec dir,std::uint8_t material,double metres) noexcept {
    const auto near_port=dir-Vec{0,0,1};
    const auto near_crossing=dir-crossing_frame.center();
    const auto meters2=dot(near_crossing,near_crossing)*radius*radius;
    // A thin stream can be narrower than a texel. Keep it connected at
    // map scale by using a cartographic minimum stroke in the color layer.
    // Never change the elevation, transit costs or placement tests here.
    if (metres>=3. && metres<6400. && meters2<130'000.*130'000.) {
        const auto p=river_coordinates(dir);
        if (p.y>=-112'000 && p.y<78'000 && std::abs(p.x)<11'000) {
            const auto [center,width]=river(p.y);
            const auto raw=std::abs(p.x-center);
            const auto weight=1.-ramp(52'000.,78'000.,p.y);
            const double stroke=(.83-.19*ramp(900.,3700.,metres))*metres*weight;
            if (raw<stroke && stroke>width*.35) return metres<1100.?4:5;
        }
    }
    if (metres>35'000. || material==7 || (material>3 && material<7)) return material;
    if (dot(near_port,near_port)<1.65e-8 || meters2<650.*650.) return material;
    auto octave=[&](double size) {
        return metres<size*.44?land_noise(dir,size)*(1.-ramp(size*.14,size*.44,metres)):0.;
    };
    // The coastal fixture already contains terrain at regional scales.
    // Beyond it, a broad, warped ridgeline network breaks up flat colors.
    const auto regional=ramp(.003,.085,dot(near_port,near_port));
    double relief=0.;
    if (regional>0.) {
        const auto w=octave(73'000.);
        auto p=dir+Vec{w*.00137,w*.00081,-w*.00093};
        const auto ridge=metres<12900?
            (std::abs(land_noise(p,31'000.))-.35)*(1.-ramp(3200.,12900.,metres)):0.;
        relief=(.47*w-.78*ridge+.41*octave(12'500.)+.31*octave(3'870.))*regional;
    }
    if (material<=3) {
        if (material==0 || regional==0.) return material;
        const auto f=relief+.11*octave(1560.);
        return static_cast<std::uint8_t>(std::clamp(static_cast<int>(material)+
            (f>.53?1:f<-.52?-1:0),0,4));
    }
    const auto micro=.48*octave(970.)+.38*octave(207.)+.27*octave(49.)+
        .13*octave(12.)+.06*octave(2.1);
    if (material>=12) {
        const auto f=relief+micro*.7;
        return static_cast<std::uint8_t>(std::clamp(static_cast<int>(material)+
            (f>.28?1:f<-.29?-1:0),11,15));
    }
    const double m=material;
    // Quantize once after mixing scales. Midrange shading remains coherent
    // across tile boundaries and turns into the fine ground palette in town.
    const auto wide=m+relief*1.97;
    const auto local=9.53+(m-9.5)*.52+micro*2.75+relief*1.16;
    const auto shade=lerp(m,lerp(local,wide,ramp(25.,1100.,metres)),
                          ramp(650.*650.,1680.*1680.,meters2));
    return static_cast<std::uint8_t>(std::clamp(std::floor(shade+.5),8.,11.));
}
inline void decode(Cell cell, std::span<std::uint8_t> data) {
    constexpr unsigned side = 64;
    const auto a = axes(cell.face);
    const double k = 2. / (1u<<cell.level);
    for (unsigned j = 0; j < side; ++j) {
        auto row = a.normal + a.y*((cell.y+(j+.5)/side)*k-1.);
        for (unsigned i = 0; i < side; ++i) {
            auto ray = row + a.x*((cell.x+(i+.5)/side)*k-1.);
            auto dir=ray*(1/std::sqrt(dot(ray,ray)));
            data[j*side+i]=cover_color(dir,sample(dir),k*radius/side);
        }
    }
}
} // namespace lab::terrain
