#pragma once

#include "art.hpp"
#include "frame_trace.hpp"
#include "city_layer.hpp"
#include "street_draw.hpp"
#include "traffic_frame.hpp"
#include "visit_sites.hpp"
#include "vegetation.hpp"
#include "world_map.hpp"
#include "survey.hpp"
#include "marks.hpp"
#include "streaming.hpp"
#include <meridian/stream.hpp>
#include <meridian/clusters.hpp>
#include <meridian/surface_index.hpp>
#include <meridian/time.hpp>
#include <cmath>
#include <numbers>
#include <string>

namespace lab {
using namespace meridian::planet;
using namespace meridian::pixels;

struct Scene {
    using U32 = std::uint32_t;
    using U64 = std::uint64_t;
    static constexpr U32 kind=0xf0000000u, number=0x0fffffffu;
    static constexpr U32 harbor_id=0x10000000, town_id=0x20000000, block_id=0x30000000;
    static constexpr U32 trip_id=0x40000000, pin_id=0x50000000, bridge_id=0x60000000;
    static constexpr U32 village_id=0x70000000, district_id=0x80000000, convoy_id=0x90000000;
    static constexpr U32 resident_id=0xa0000000u,street_id=0xb0000000u;
    static constexpr double native = 4.*std::numbers::sqrt2/32;
    static constexpr double tau = 2*std::numbers::pi;
    static constexpr U32 slots = streaming::slots;
    static TileBudget config() { return streaming::budget(); }

    d3d11::Renderer& gpu;
    Camera camera;
    Art art;
    city::District city_site;
    city::CityLayer city_layer;
    city::StreetDraw streets;
    survey::Coast tide;
    marks::Board markings;
    TileStream stream;
    Batch batch;
    U32 lighting = 0;
    bool marker = true, ring_enabled=true;
    struct Object { Vec anchor; Region region; double size; };
    std::vector<Object> town, ports;
    SurfaceIndex buildings;
    VillageCache cache;
    Vegetation woodland;
    bool synchronous{};
    pixels::MipFilter mip_filter=pixels::MipFilter::blend;
    U32 remote_begin{},primary_sites{};
    WorldMap map;
    std::array<Region,8> houses;
    std::array<Region,3> fields;
    std::vector<Sight> visible;
    U32 selected{};
    std::optional<Point> pointer;
    QueryStats feature_stats{};
    std::array<Vec,Crossing::nodes> intersections;
    std::array<Region,8> towers,boats,birds;
    std::array<Region,20> walkers,townsfolk;
    std::array<Region,40> pedestrians;
    pixels::Clusters crowd;
    U32 represented{},figures{},selected_group{},on_boats{};
    bool grouped=true,team_visible{};
    std::array<Region,6> waves;
    U64 serial = 0;
    Vec landing = {0,0,1};
    Frame shore;

    Scene(d3d11::Renderer& device, Viewport size, const std::filesystem::path& atlas,
          unsigned workers,U64 decoded_bytes=streaming::decoded_bytes)
        : gpu(device),camera(terrain::radius,size),art(gpu,atlas),city_layer(art),
          stream(config(),64*64,workers,[this](Cell c,auto data){tide.decode(c,data);markings.apply(c,data);},decoded_bytes) {
        synchronous=workers==0;
        home();
        auto load = [&](auto& array, const std::string& name) {
            for (std::size_t i = 0; i < array.size(); ++i)
                array[i] = art[name+std::to_string(i)];
        };
        load(houses,"villa"); load(fields,"field");
        load(towers,"tower"); load(boats,"boat"); load(birds,"bird");
        load(walkers,"walk"); load(townsfolk,"town"); load(waves,"wave");
        load(pedestrians,"step");
        stream.roots([this](U32 slot,auto data){gpu.upload(slot,data);});
        city_layer.prime(gpu,city_site.view);
        batch.reserve(4096);
        for (unsigned y=0; y<Crossing::height; ++y)
            for (unsigned x=0; x<Crossing::width; ++x)
                intersections[Crossing::at(x,y)] = terrain::crossing_frame.surface(
                    terrain::crossing_offset(x,y),camera.radius());
        for (int i = -26; i <= 26; ++i) for (int j = -26; j <= 26; ++j) {
            double x = (i-j)*11.5, y = (i+j)*11.5+436;
            if (y < terrain::coast(x)+6 || std::hypot(x,y) > 730) continue;
            auto key = draw(71,static_cast<unsigned>(i+27),static_cast<unsigned>(j+27),0);
            auto n = key%24;
            if (i%5==0 || j%5==0) continue;
            Vec anchor = shore.surface({x,y},camera.radius());
            if (terrain::sample(anchor)<7) continue;
            if (!terrain::district(x,y)) {
                if (n>8) continue;
                town.push_back({anchor,n < 4 ? art["pine"] : art["olive"],.86});
                continue;
            }
            auto& region = n < 2 ? art["hall"] : n < 4 ? art["stall"] :
                n < 6 ? art["olive"] : n < 8 ? art["pine"] : houses[(key>>23)%8];
            town.push_back({anchor,region,n < 2 ? .55 : n < 4 ? .78 : .96+(key%5)*.07});
        }
        const auto& addresses=district_sites();
        remote_begin=addresses.remote_begin;
        primary_sites=addresses.primary_sites;
        ports.reserve(addresses.ports.size());
        for (auto p:addresses.ports) ports.push_back({p.anchor,art["marker"],p.size});
        map.populate();
        require(primary_sites>remote_begin+20 && ports.size()<=65536,"settlement key space");
        std::vector<Anchor> anchors;
        anchors.reserve(town.size()+ports.size());
        for (U32 i=0;i<town.size();++i) {
            auto& b=town[i];
            const auto& r=b.region;
            const double reach=std::max({std::abs(r.pivot_x),std::abs(r.pivot_y),
                std::abs(static_cast<float>(r.texels.width)-r.pivot_x),
                std::abs(static_cast<float>(r.texels.height)-r.pivot_y)});
            anchors.push_back({town_id+i,b.anchor,b.size*native*reach,0,1});
        }
        for (U32 i=0;i<ports.size();++i)
            anchors.push_back({pin_id+2+i,ports[i].anchor,200.,0,i<primary_sites?2u:4u});
        buildings=SurfaceIndex(std::move(anchors));
    }
    void home() {
        camera.focus(shore);
        camera.set_zoom(IsoGrid{}.zoom_for(camera));
    }
    void put(Region region,Point p,double w,double h,U32 layer,double alpha=1,
             bool snap=true,U32 token=0,U32 palette=UINT32_MAX) {
        if (alpha <= 0 || w<=0 || h<=0) return;
        const auto depth = static_cast<std::int32_t>(std::clamp(p.y*256,-2.e9,2.e9));
        const auto shown=batch.add({region,{layer,depth,++serial},static_cast<float>(p.x),static_cast<float>(p.y),
            static_cast<float>(w),static_cast<float>(h),palette==UINT32_MAX?lighting:palette,
            static_cast<float>(std::clamp(alpha,0.,1.)),snap,token},art.mips,mip_filter);
        if (shown && token && token==selected)
            pointer=Point{p.x,p.y-region.pivot_y*h-10.};
    }
    void traveler(Region r,Point p,double size,U32 layer,double opacity,U32 id,U32 palette=UINT32_MAX) {
        if (selected==id && camera.zoom()<4.) {
            // Reuse the original air mask. Four shifted, solid-tint copies
            // form a one-native-pixel outline without expanding the atlas.
            const auto step=std::max(1.,std::round(size));
            for (Point shift:{Point{-step,0},Point{step,0},Point{0,-step},Point{0,step}})
                put(r,p+shift,size,size,23,opacity,true,0,Art::rim);
            layer=24;
        }
        put(r,p,size,size,layer,opacity,true,id,palette);
    }
    U32 pick(U32 x,U32 y) const {
        auto hit=batch.pick(x,y,art.view());
        return hit?hit->token:city_layer.pick(camera,block_id,x,y);
    }
    void highlight() {
        if (!selected || !pointer) return;
        for (unsigned i=0;i<6;++i) {
            auto at=*pointer+Point{0,-static_cast<double>(i*2)};
            put(art.inks[0],at,7+4*i,6,62);
            put(art.inks[9],at,3+4*i,2,63);
        }
    }
    Vec tracked(const TrafficFrame& f,double t) const {
        auto id=f.track.id;
        if (f.capital) return city::street_focus(f.capital->where(id,t)).center();
        const auto it=std::lower_bound(f.agents.begin(),f.agents.end(),id,
            [](const Motion& m,unsigned key){return m.id<key;});
        if (it==f.agents.end() || it->id!=id)
            return intersections[f.track.finish==UINT64_MAX?f.track.home:f.track.target];
        const auto a=intersections[it->from],b=intersections[it->to];
        return unit(a+(b-a)*std::clamp(it->phase+t*it->speed,0.,1.));
    }
    void mark_tracked(const TrafficFrame& f,double t) {
        if (selected!=(f.capital?street_id:trip_id)+f.track.id) return;
        if (!pointer) {
            auto at=camera.project(tracked(f,t));
            if (at.visible) pointer=at.pixel+Point{0,-10};
        }
        if (!pointer || !f.team || editor.active || camera.zoom()>5.) return;
        const auto& team=f.team;
        const auto& v=camera.viewport();
        const double scale=std::clamp(std::round(v.height/480.),1.,3.);
        const auto center=*pointer+Point{0,-18.-5.*scale};
        if (center.x<0 || center.y<0 || center.x>=v.width || center.y>=v.height) return;
        team_visible=true;
        auto block=[&](int x,int y,int w,int h,U32 ink,U32 layer) {
            put(art.inks[ink],center+Point{(x+w*.5)*scale,(y+h*.5)*scale},w*scale,h*scale,
                layer,1.,true,0,0);
        };
        // One tile per contributor. The underline follows the selected
        // person. The other band measures work, independent of arrival count.
        block(-18,-6,36,12,0,59);
        block(-17,-7,34,1,0,59);
        block(-17,6,34,1,0,59);
        for (U32 k=0;k<4;++k) {
            const int x=static_cast<int>(k)*8-15;
            block(x,-5,6,4,(team.mask&(1u<<k))?15:1,60);
            if (k==f.track.id%4) block(x,0,6,1,5,60);
        }
        block(-16,2,32,3,1,60);
        const auto fill=team.finish?32:static_cast<int>(32*team.value/team.target);
        if (fill) {
            const U32 ink=team.finish?(team.finish>team.due?8u:12u):9u;
            block(-16,2,fill,3,ink,61);
        }
    }
    void harbour(Point p,double s,double seconds) {
        const auto z = camera.zoom();
        const double alpha = 1.-terrain::ramp(4.4,5.7,z);
        const double sy = s*camera.compression()*2;
        auto pos = [&](double x,double y) { return p+Point{(x-256)*s,(y-168)*sy}; };
        const auto t = std::fmod(seconds,8.)/8.;
        const auto anim = static_cast<unsigned>(seconds*8)%8;
        auto sprite = [&](const Region& region,double x,double y,U32 plane) {
            put(region,pos(x,y),s,sy,plane,alpha,true,harbor_id+plane);
        };
        sprite(art["ground"],256,168,20);
        sprite(art["hall"],206,182,21);
        sprite(towers[anim],337,112,22);
        sprite(art["stall"],398,208,23);
        sprite(art["square"],256,168,24);
        sprite(art["pier"],256,168,25);
        sprite(boats[anim],91,259,26);
        const double moving = 1-terrain::ramp(2.1,4.,z);
        U32 index_walk=31;
        const auto walk = [&](double x,double y,bool backwards,bool carrying,int stride) {
            auto index = (carrying?10:0)+(backwards?5:0)+std::clamp(stride,-2,2)+2;
            put(walkers[index],pos(x,y),s,sy,27,moving,true,harbor_id+index_walk++);
        };
        const double stride = std::sin(seconds*tau*1.35);
        const auto a = .5-.5*std::cos(t*tau*2);
        const auto b = std::cos(t*tau+.3);
        const auto c = std::sin(t*tau-.74);
        walk(186+42*a,237-21*a,std::sin(t*tau*2)<0,false,static_cast<int>(std::round(stride*2)));
        walk(301+12*b,224-6*b,std::sin(t*tau+.3)>0,true,static_cast<int>(std::round(2*b)));
        walk(291-10*c,164+13.75*c,std::cos(t*tau-.74)>0,false,static_cast<int>(std::round(-2*stride)));
        for (unsigned i = 0; i < 4; ++i) {
            const auto x = std::fmod(t*550+140*i,550.)-24;
            const auto y = 48+i*32+std::sin(t*tau+i)*13;
            put(birds[(anim+i)%8],pos(x,y),s,sy,30,moving);
        }
    }
    void sea(Point port,double s,double seconds) {
        const auto alpha = 1.-terrain::ramp(1.4,3.85,camera.zoom());
        if (!alpha) return;
        const auto wave_scale = std::max(.7,s);
        for (unsigned i = 0; i < 2600; ++i) {
            auto id = draw(44,i,9,0);
            auto x = static_cast<int>(id%2600)-1300;
            auto y = static_cast<int>((id>>19)%1070)-260;
            double drift = std::sin(seconds*1.8 + i*39.79);
            Point p = port + Point{(x+2*drift)*s,y*s};
            if (p.x < -32 || p.y < 0 || p.x > camera.viewport().width+32 ||
                p.y > camera.viewport().height) continue;
            if (y < -120 && -y*native*2 > terrain::coast(x*native)-9) continue;
            const auto feather = (1.-terrain::ramp(960.,1300.,std::abs(double(x))))*
                (1.-terrain::ramp(570.,810.,double(y)));
            put(waves[(id>>36)%waves.size()],p,wave_scale,wave_scale,1,
                alpha*(.36+.33*drift)*feather);
        }
    }
    void draw_scene(double seconds) {
        const auto ppm = camera.pixels_per_metre();
        const auto s = native*ppm;
        const auto z = camera.zoom();
        const auto port = camera.project(landing);
        if (port.facing > 0 && z<5.7) sea(port.pixel,s,seconds);
        std::vector<U64> local_sites;
        U64 last_cell=UINT64_MAX;
        auto exclude=[&](Cell cell,Vec point) {
            const auto port_delta=point-landing;
            if (dot(port_delta,port_delta)<1.7e-8) return true;
            const auto crossing_delta=point-terrain::crossing_frame.center();
            if (dot(crossing_delta,crossing_delta)<1.35e-7) {
                const auto local=terrain::crossing_frame.local(point,camera.radius());
                if (local) {
                    auto xy=city::grid.coordinates(*local);
                    if (std::abs(xy.x)<130. && std::abs(xy.y)<98.) return true;
                    const auto x=static_cast<int>(std::round(xy.x));
                    const auto y=static_cast<int>(std::round(xy.y));
                    if (city::inside(x,y) && city_site.plan.grid().owner(x,y)) return true;
                }
            }
            if (cell.key()!=last_cell) {
                buildings.nearby(cell.sample(),340.,camera.radius(),6,local_sites);
                last_cell=cell.key();
            }
            for (auto key:local_sites) {
                const auto i=key-pin_id-2;
                const auto delta=point-ports[i].anchor;
                const auto d=(2+((draw(99637,i,1,0)>>11)%4))*26.+10;
                if (dot(delta,delta)*camera.radius()*camera.radius()<d*d) return true;
            }
            return false;
        };
        woodland.draw(camera,art,synchronous,exclude,[&](Region r,Point p,double size,double alpha){
            put(r,p,size*s,size*s,11,alpha);
        });
        const auto town_opacity = 1-terrain::ramp(6.,8.2,z);
        cache.begin(synchronous?64u:2u);
        const auto mask=2u | (town_opacity>0?1u:0u) | (200.*ppm>14?4u:0u);
        feature_stats=buildings.visible(camera,{0,36,mask},visible);
        if (town_opacity>0) {
            for (auto& p:visible) {
                if ((p.id&kind)!=town_id) continue;
                const auto& b=town[p.id-town_id];
                const auto k=b.size*s;
                put(b.region,p.pixel,k,k,10,town_opacity,true,static_cast<U32>(p.id));
            }
            for (unsigned i = 0; i < 120; ++i) {
                auto key = draw(33,i,40,0);
                auto x = static_cast<int>(key%1600)-800+std::sin(seconds*.17+i)*15.;
                auto y = -90-static_cast<int>((key>>20)%520);
                auto v = shore.surface({x,double(y)},camera.radius());
                auto p = camera.project(v);
                if (p.visible && terrain::sample(v)<6)
                    put(art["sail"],p.pixel,s*1.2,s*1.2,12,town_opacity);
            }
        }
        if (port.facing > 0 && z<5.7) harbour(port.pixel,s,seconds);
        if (city_layer.stats.detail==0 && s*32.<5.4 && s*32.>.09) {
            const auto width=s*32.;
            auto landmarks=[&](const std::vector<U32>& ids,double minimum,double threshold) {
                const auto strength=(1.-terrain::ramp(threshold*.64,threshold,width))*
                    terrain::ramp(.09,.5,width);
                if (strength<=0) return;
                for (auto id:ids) {
                    const auto* place=city_site.plan.find(id);
                    if (!place) continue;
                    auto p=camera.project(terrain::crossing_frame.surface(
                        city::grid.offset(city::center(place->plot)),camera.radius()));
                    if (p.facing<=0) continue;
                    const auto t=city::type(*place);
                    const auto graphic=t==city::crown?"crown":t==city::bastion?"bastion":
                        t==city::gate_x?"gate0":"gate1";
                    const auto large=std::max(s,minimum*std::clamp(width,.47,1.));
                    put(art[graphic],p.pixel,large,large,12,strength,false,block_id+id);
                }
            };
            landmarks(city_site.places.landmarks,.195,5.4);
            landmarks(city_site.places.gates,.145,3.6);
            landmarks(city_site.places.towers,.119,3.2);
        }
        for (const auto& p:visible) {
            if ((p.id&kind)!=pin_id) continue;
            const auto site=static_cast<U32>(p.id-pin_id-2);
            const auto& obj=ports[site];
            const double scale=obj.size*ppm;
            double detail=terrain::ramp(14.,49.,p.radius_px);
            if (detail>0.) {
                const auto* district=cache.get(art,obj.anchor,site);
                if (district) {
                    for (const auto& part:district->parts) {
                        auto location=camera.project(part.anchor);
                        if (location.facing<0) continue;
                        const auto k=s*part.size;
                        const double sy=part.ground?k*camera.compression()*2:k;
                        const bool street_pick=editor.active && editor.site==site;
                        const auto id=part.ground && !street_pick?0:village_id+site*4096+part.slot;
                        put(part.sprite,location.pixel,k,sy,part.ground?6:11,detail,true,id);
                    }
                } else detail=0;
            }
            if (!marker || chart.enabled || map.visible || detail>=1 || scale<54) continue;
            auto size=std::clamp(scale/460.,.25,1.05);
            const auto atlas_fade=terrain::ramp(54,175,scale);
            put(obj.region,p.pixel,size,size,40,atlas_fade*(1.-detail),true,static_cast<U32>(p.id));
        }
        if (marker && !chart.enabled && !map.visible && port.visible && z>4.2) {
            auto k = std::clamp(1.66-(z-4.2)*.052,.72,1.66);
            put(art["marker"],port.pixel,k,k,50,terrain::ramp(4.2,5.4,z),true,pin_id);
        }
    }

    void traffic_view(const TrafficFrame* state,double interpolation,double seconds,
                      const city::StreetFrame* street=nullptr) {
        const auto& origin = terrain::crossing_frame;
        const auto center = camera.project(origin.center());
        const auto viewport = camera.viewport();
        const auto ppm = camera.pixels_per_metre();
        const auto z = camera.zoom();
        const double radius_px = 820.*ppm;
        if (center.facing <= 0 || center.pixel.x < -radius_px || center.pixel.y < -radius_px ||
            center.pixel.x > viewport.width+radius_px || center.pixel.y > viewport.height+radius_px)
            return;
        const auto mark = terrain::ramp(6.5,8.2,z);
        if (marker && !chart.enabled && !map.visible && mark>0.) put(art["marker"],center.pixel,1.3,1.3,50,mark,true,pin_id+1);
        if (z>=7) return;
        const auto fade = 1.-terrain::ramp(5.7,7.,z);
        const auto s = native*ppm;
        // A precomputed anchor for every street intersection. Motion and
        // the local road raster use the same 16 m, 2:1 world-space grid.
        std::array<Point,Crossing::nodes> screen;
        for (unsigned i = 0; i < screen.size(); ++i)
            screen[i] = camera.project(intersections[i]).pixel;
        const auto basis_x = screen[1]-screen[0];
        const auto basis_y = screen[Crossing::width]-screen[0];
        const auto at = [&](unsigned x,unsigned y) { return screen[Crossing::at(x,y)]; };
        const auto anim = static_cast<unsigned>(seconds*8);
        const auto& small = art["dot"];
        if (state && state->ferry.mode) {
            constexpr unsigned x=32,y=40;
            auto p = (at(x,y)+at(x+1,y+1))*.5;
            // In the scheduled-service fixture leave a low cargo yard at
            // the receiving quay, so an unrelated tall roof cannot intersect
            // the boats that enter the landing.
            if (p.x>=-110*s && p.y>=-32*s && p.x<=viewport.width+110*s &&
                    p.y<=viewport.height+145*s) {
                for (int j=0;j<3;++j) for (int i=0;i<3;++i) {
                    const auto spot=p+basis_x*((i-1)*.235)+basis_y*((j-1)*.235);
                    put(art["road0"],spot,s*1.06,s*1.06,7,fade);
                    if ((i==2 && j!=1) || (i==0 && j==2) || (i==1 && j==2))
                        put(art["crate"],spot,s*1.06,s*1.06,15,fade,true,bridge_id+40);
                }
            }
        }
        for (auto y : {8u,24u,40u}) {
            if (street && (y==40 || s*32.>=15.)) continue;
            const auto start = at(31,y), end = at(32,y);
            const auto mid = (start+end)*.5;
            const bool shut = y==24 && (street?street->closed:state && state->closed);
            const double beam = std::max(2.,4.5*ppm);
            if (y!=40 && s*32.>=3.) {
                put(art["span"],mid,s,s,8,fade,true,bridge_id+y);
                put(art["rail"],mid,s,s,19,fade,true,bridge_id+y);
                if (shut) put(art["barrier"],mid,s,s,20,fade,true,bridge_id+y);
                if (s*32.>=15. || !shut) continue;
            }
            if (y==40) {
                if (!state || !state->ferry.mode) put(boats[(anim/2)%8],mid,s*.48,s*.48,10,fade);
                else {
                    // Keep waiting passengers ashore. Every visible departure
                    // is backed by a real cohort with the same entry/exit.
                    const auto& ferry=state->ferry;
                    for (auto t:{.08,.92})
                        put(art["landing"],start+(end-start)*t,s*.92,s*.92,12,fade,true,bridge_id+y);
                    for (unsigned i=0;i<ferry.count;++i) {
                        const auto& boat=ferry.sailing[i];
                        const auto t=std::clamp((static_cast<double>(state->tick-boat.start)+interpolation)/
                                                static_cast<double>(boat.end-boat.start),0.,1.);
                        // The channel occupies the middle 72% of the span.
                        // The source boat's waterline lies below its pivot.
                        // Berths are staggered along the bank for overlap.
                        const double berth=boat.start%20==0?-.145:.145;
                        const auto keel=start+(end-start)*(.215+.57*t)+basis_y*berth;
                        const auto p=keel-Point{0,s*.34*18.};
                        const auto id=trip_id+boat.id;
                        if (selected==id) selected_group=boat.count;
                        const auto ink=std::max(1.,1.1*ppm);
                        for (int j=1;j<=3;++j) {
                            const double dist=j*.038;
                            if (t<=dist) continue;
                            for (double side:{-1.,1.}) {
                                const auto foam=keel-basis_x*dist+basis_y*(side*(.08+dist*.35));
                                put(art.inks[15],foam,ink*1.3,ink*.45,12,fade*(1.-j*.18));
                            }
                        }
                        traveler(boats[(anim/2)%8],p,s*.34,21,fade,id);
                        if (p.x>=0 && p.y>=0 && p.x<viewport.width && p.y<viewport.height)
                            on_boats+=boat.count;
                    }
                }
            } else {
                const int steps = std::max(4,static_cast<int>(std::ceil(16*ppm)));
                for (int j = 0; j <= steps; ++j) {
                    auto p = start+(end-start)*(static_cast<double>(j)/steps);
                    put(art.inks[1],p+Point{0,.18*beam},beam,beam*.72,8,fade);
                    put(art.inks[shut ? 6 : 3],p,beam,beam*.58,9,fade,true,bridge_id+y);
                }
            }
            if (y==40 && state && state->ferry.mode) continue;
            for (auto p : {start,end}) {
                put(art.inks[0],p,beam*.82,beam*.62,10,fade);
                put(art.inks[shut?7:9],p,beam*.5,beam*.4,11,fade);
            }
            if (shut) {
                for (int j=-5; j<=5; ++j) {
                    const auto off = j*std::max(1.5,ppm*.58);
                    for (double flip : {-1.,1.}) {
                        const auto pos = mid+Point{off,flip*off};
                        const auto px = std::max(2.5,ppm*.91);
                        put(art.inks[0],pos,px+2,px+2,28,fade);
                        put(art.inks[7],pos,px,px,29,fade,true,bridge_id+y);
                    }
                }
            }
        }
        if (!state || !state->agents.size()) return;
        const double individual = 1.-terrain::ramp(2.7,3.6,z);
        if (individual<1.) {
            for (unsigned node=0;node<state->flows.size();++node) {
                const auto& flow = state->flows[node];
                if (!flow.moving && !flow.waiting) continue;
                const auto aggregate = flow.waiting ? flow.waiting : flow.moving;
                const auto diameter = std::clamp(std::log2(1.+aggregate)*.88,1.2,11.);
                const auto opacity = fade*(1.-individual);
                put(art.inks[0],screen[node],diameter+1,diameter+1,16,opacity*.78);
                put(art.inks[flow.waiting?7:15],screen[node],diameter,diameter,17,opacity);
            }
        }
        if (!individual) return;
        const double detailed = terrain::ramp(.15,.31,s);
        const auto& agents=state->agents;
        auto actor=[&](U32 index,Point p,U32 count) {
            const auto& motion=agents[index];
            const auto token=trip_id+motion.id;
            if (selected==token) selected_group=count;
            ++figures;
            if (detailed<1.) {
                const double scale = std::clamp(.6+ppm*.2,.7,1.6);
                const auto& dot = motion.queued ? art.inks[7] : small;
                const double k = motion.queued ? scale*2.4 : scale;
                put(dot,p,k,k,16,fade*individual*(1.-detailed),true,token);
            }
            if (detailed>0.) {
                const auto hash=draw(42,motion.id,5,0);
                const unsigned frame = motion.queued ? 2 : (motion.id+anim)%5;
                const bool left=motion.queued?bool(hash&1):screen[motion.to].x<screen[motion.from].x;
                const auto pose=frame+(left?5u:0u)+((hash>>2)%3==0?10u:0u);
                const auto coat=static_cast<U32>((hash>>9)%5);
                const auto palette=coat?3+coat*3+lighting:lighting;
                const auto& people=hash%4==0?walkers:townsfolk;
                traveler(people[pose],p,s,15,fade*individual*detailed,token,palette);
            }
        };
        if (grouped) crowd.begin(std::max(1.25,s*19.),std::max(1.,s*11.5));
        auto submit=[&](U32 index) {
            const auto& motion=agents[index];
            if (state->ferry.mode && motion.from==Crossing::at(31,40) &&
                motion.to==Crossing::at(32,40)) return;
            const double t = std::clamp(motion.phase + interpolation*motion.speed,0.,1.);
            const auto step = screen[motion.to]-screen[motion.from];
            auto p=screen[motion.from]+step*t;
            const auto key=draw(42,motion.id,3,0);
            if (motion.queued) {
                // Lay out waiting figures along legal approaches. Never
                // interpolate a waiting trip across a span of open water.
                const auto x=motion.from%Crossing::width,y=motion.from/Crossing::width;
                const bool along=y==8 || (y==40 && !state->ferry.mode) || (y==24 && !state->closed);
                std::array<Point,4> arms;
                unsigned available=0;
                if (y) arms[available++]=basis_y*(-.354);
                if (x>0 && (x!=32 || along)) arms[available++]=basis_x*(-.354);
                if (y+1<Crossing::height) arms[available++]=basis_y*.354;
                if (x+1<Crossing::width && (x!=31 || along)) arms[available++]=basis_x*.354;
                const auto slot=motion.rank%(available+1);
                if (slot) p=p+arms[slot-1];
                if (!grouped) {
                    const double sx=(static_cast<double>(key&255)/127.5-1)*.06;
                    const double sy=(static_cast<double>((key>>8)&255)/127.5-1)*.06;
                    p=p+basis_x*sx+basis_y*sy;
                }
            } else {
                // Small lane offset, anchored at the exact endpoints.
                const double sign=motion.from<motion.to?1.:-1.;
                const double lane=sign*(.038+.04*static_cast<double>(key&255)/255.)*4*t*(1.-t);
                p=p+(std::abs(static_cast<int>(motion.from)-static_cast<int>(motion.to))==1
                    ?basis_y:basis_x)*lane;
            }
            if (p.x < -24*s || p.y < -6*s || p.x > viewport.width+24*s ||
                p.y > viewport.height+36*s) return;
            ++represented;
            if (grouped) static_cast<void>(crowd.add(p.x,p.y,index));
            else actor(index,p,1);
        };
        // Keep an exact, individually selectable representative for a
        // watched journey, even if its normal slot is occupied by a crowd.
        U32 first=UINT32_MAX;
        if (grouped && (selected&kind)==trip_id) {
            const auto id=selected&number;
            const auto i=std::lower_bound(agents.begin(),agents.end(),id,
                [](const Motion& m,U32 wanted){return m.id<wanted;});
            if (i!=agents.end() && i->id==id) {
                first=static_cast<U32>(i-agents.begin());
                submit(first);
            }
        }
        for (U32 i=0;i<agents.size();++i) if (i!=first) submit(i);
        if (grouped) {
            U32 total=0;
            for (auto& g:crowd.groups()) {
                actor(g.key,{g.x,g.y},g.count);
                total+=g.count;
            }
            require(total==represented,"lost screen group member");
        }
    }


    std::vector<Point> local_positions;
    std::vector<daily::Load> local_bins;
    U32 local_markers{},local_members{},local_queued{};
    // Each occupied district supplies its own visible count. Ground-level
    // motion is drawn from a copy of the selected network, never inferred
    // from a curve through the settlement or a randomly animated crowd.
    void draw_shifts(const daily::Observation& data,double within) {
        if (!data || chart.enabled || editor.active) return;
        if (map.visible) {
            const auto blend=terrain::ramp(5.15,6.9,camera.zoom());
            const auto scale=std::max(1.,std::round(camera.viewport().height/960.));
            crowd.begin(12.*scale,12.*scale);
            local_bins.clear();
            auto add=[&](const daily::Spot& s) {
                auto p=camera.project(map.center(s.district));
                if (!p.visible) return;
                const auto i=crowd.add(p.pixel.x,p.pixel.y,s.district);
                if (local_bins.size()==i) local_bins.emplace_back();
                local_bins[i].moving+=s.people.moving;
                local_bins[i].queued+=s.people.queued;
            };
            for (auto& s:data.busy) if (selected==district_id+s.district) add(s);
            for (auto& s:data.busy) if (selected!=district_id+s.district) add(s);
            for (U32 i=0;i<local_bins.size();++i) {
                const auto& g=crowd.groups()[i];
                const auto load=local_bins[i];
                const auto id=district_id+g.key;
                const U32 style=load.queued*4>load.total()?3u:0u;
                const auto k=scale*(style || load.total()>=150?1.:.8);
                put(art.beacons[style],{g.x,g.y},k,k,51,blend,true,id);
                if (selected==id) {
                    local_members=load.total();
                    local_queued=load.queued;
                }
            }
            local_markers=static_cast<U32>(local_bins.size());
        }
        if (camera.zoom()>5.8 || !data.tick) return;
        const auto focus=data.focus;
        const auto anchor=map.center(focus.district);
        const auto center=camera.project(anchor);
        if (center.facing<0. || length(camera.frame().center()-anchor)*camera.radius()>5200.) return;
        const auto frame=Frame(anchor);
        std::array<Point,daily::nodes> pts;
        for (U32 i=0;i<daily::nodes;++i) {
            const auto x=(static_cast<int>(i%3)-1)*5;
            const auto y=(static_cast<int>(i/3)-1)*5;
            pts[i]=camera.project(Village::cell.anchor(frame,camera.radius(),{x,y})).pixel;
        }
        const auto s=native*camera.pixels_per_metre();
        const auto fade=1.-terrain::ramp(4.65,5.8,camera.zoom());
        const auto detail=terrain::ramp(.16,.33,s);
        const auto tick=data.tick?data.tick-1:0;
        const auto wave=focus.ordinal(tick);
        const auto start=focus.begins(wave);
        // Small barrier across the actual closed lane, including at pause.
        if (tick>=start+daily::close_at && tick<start+daily::reopen_at) {
            auto p=(pts[3]+pts[4])*.5;
            for (int k=-3;k<=3;++k) {
                auto q=p+(pts[7]-pts[4])*(k*.039);
                put(art.inks[0],q,6*s,5*s,17,fade);
                put(art.inks[k%2?7:9],q,4*s,3*s,18,fade);
            }
        }
        auto& locations=local_positions;
        locations.resize(data.trips.size());
        const auto view=camera.viewport();
        const auto selected_slot=selected&number;
        const bool has_worker=(selected&kind)==resident_id && selected_slot>=focus.agents.begin &&
            selected_slot<focus.agents.end;
        if (grouped) crowd.begin(std::max(1.4,s*14.),std::max(1.,s*10.));
        auto actor=[&](U32 i,U32 count) {
            const auto& j=data.trips[i];
            const auto id=focus.agents.begin+static_cast<U32>(j.request.id);
            const auto token=resident_id+id;
            if (selected==token) selected_group=count;
            const bool idle=j.stage==Stage::queued;
            const auto [a,b]=daily::ends(j.link);
            const auto key=draw(742,id,2,0);
            const auto color=static_cast<U32>((key>>8)%5);
            const auto palette=color?3+color*3+lighting:lighting;
            const auto pose=(idle?2u:static_cast<U32>((tick+id)%5))+
                (pts[b].x<pts[a].x?5u:0u)+(id%3==0?10u:0u);
            const auto p=locations[i];
            const auto& figureset=(key%4==0?walkers:townsfolk);
            if (detail<1.) put(art.inks[idle?7u:9u],p,2.,2.,15,fade*(1.-detail),true,token);
            if (detail>0.) traveler(figureset[pose],p,s,11,fade*detail,token,palette);
            ++figures;
        };
        auto submit=[&](U32 i) {
            const auto& j=data.trips[i];
            const auto [a,b]=daily::ends(j.link);
            const auto key=draw(110,focus.agents.begin+j.request.id,1,0);
            const auto off=[](U64 k){return (static_cast<double>(k&255)/255.-.5);};
            auto p=pts[a];
            if (j.stage==Stage::moving) {
                const auto elapsed=static_cast<double>(tick-j.entered)+std::clamp(within,0.,1.);
                const auto t=std::clamp(elapsed/static_cast<double>(j.due-j.entered),0.,1.);
                const auto cross=(a/3==b/3)?pts[3]-pts[0]:pts[1]-pts[0];
                const auto lane=(a<b?1.:-1.)*(.05+off(key)*.065);
                p=p+(pts[b]-pts[a])*t+cross*(lane*4.*t*(1.-t));
            } else {
                // Spread the queue over the start junction, never forward
                // into the road being waited for.
                p=p+(pts[3]-pts[0])*(off(key)*.19)+(pts[1]-pts[0])*(off(key>>8)*.19);
            }
            if (p.x<-24*s || p.y<-4*s || p.x>view.width+24*s || p.y>view.height+40*s) return;
            ++represented;
            locations[i]=p;
            if (grouped) static_cast<void>(crowd.add(p.x,p.y,i));
            else actor(i,1);
        };
        U32 first=UINT32_MAX;
        if (has_worker) {
            const auto id=selected_slot-focus.agents.begin;
            if (auto j=data.find(id)) {
                first=static_cast<U32>(j-data.trips.data());
                submit(first);
            } else {
                const auto memory=daily::Memory::from(data.people[id]);
                const auto next=daily::plan(focus,id,memory,memory.count);
                pointer=pts[next.trip.origin]+Point{0,-8.*s};
            }
        }
        for (U32 i=0;i<data.trips.size();++i) if (i!=first) submit(i);
        if (grouped) for (const auto& g:crowd.groups()) actor(g.key,g.count);
    }

    survey::Session chart;
    U32 drawn_route_points=0,trial_marks=0,retired_marks=0;
    bool route_line=true;
    // The line is a history of admitted links. For a moving party it stops
    // at the interpolated position in the last link, even during closures.
    U32 convoy_marks=0,trail_dots=0;
    void convoys(const regions::Census& data,double interpolation) {
        if (!map.visible || !map.show_routes || !data.geography || camera.zoom()<=9.5) return;
        const auto& atlas=*data.geography;
        const auto size=camera.viewport();
        const auto alpha=terrain::ramp(9.5,11.5,camera.zoom());
        const auto unit_size=std::clamp(std::round(size.height/900.),1.,3.);
        const auto district=(selected&kind)==district_id?selected&number:UINT32_MAX;
        const auto watching=(selected&kind)==convoy_id;
        auto stroke=[&](Vec from,Vec to,bool strong,bool wet) {
            auto p=camera.project(from),q=camera.project(to);
            if (p.facing<0 || q.facing<0 ||
                (p.pixel.x<0 && q.pixel.x<0) || (p.pixel.y<0 && q.pixel.y<0) ||
                (p.pixel.x>size.width && q.pixel.x>size.width) ||
                (p.pixel.y>size.height && q.pixel.y>size.height)) return;
            const auto line=q.pixel-p.pixel;
            const auto length=std::hypot(line.x,line.y);
            const auto density=strong?1.2:2.5;
            const auto n=std::clamp(static_cast<U32>(std::ceil(length/(unit_size*density))),1u,1024u);
            const auto d=(strong?3.:1.5)*unit_size;
            for (U32 j=0;j<n && trail_dots<5500;++j) {
                auto at=p.pixel+line*(static_cast<double>(j)/n);
                put(art.inks[0],at,d+2*unit_size,d+2*unit_size,48,alpha*(strong?.95:.72));
                put(art.inks[wet?15:9],at,d,d,49,alpha*(strong?1.:.86),true,0,0);
                ++trail_dots;
            }
        };
        for (const auto& flow:data.journeys) {
            if (district<map.size() && flow.from!=district && flow.to!=district) continue;
            const bool strong=watching && flow.id==(selected&number);
            if (watching && !strong) continue;
            auto point=map.position(data,flow,interpolation);
            const auto projected=camera.project(point);
            if (!projected.visible && !strong) continue;
            const auto token=convoy_id+static_cast<U32>(flow.id);
            const bool trace=strong || (map.connections<3 && flow.history.size()>=2);
            if (trace) {
                auto cursor=map.center(flow.from);
                for (auto k=flow.history.begin;k<flow.history.end && trail_dots<5500;++k) {
                    const auto link=data.traversed[k];
                    const auto section=atlas.graph->trace(link/2);
                    const auto edge=atlas.links[link];
                    const bool moving=flow.stage==Stage::moving && k+1==flow.history.end;
                    const double progress=moving?map.progress(data,flow,interpolation):1.;
                    const double total=static_cast<double>(section.back().cost);
                    const auto last=section.size()-1;
                    auto water=atlas.water[atlas.graph->stops()[edge.from]]!=0;
                    for (std::size_t j=1;j<last;++j) {
                        auto w=section[(link&1)?last-j:j];
                        const double cost=static_cast<double>(w.cost);
                        if (((link&1)?total-cost:cost)>=progress*total) break;
                        const auto next=atlas.grid.cell(w.cell).sample();
                        stroke(cursor,next,strong,water || atlas.water[w.cell]);
                        cursor=next;
                        water=atlas.water[w.cell]!=0;
                    }
                    const auto next=moving?point:map.center(edge.to);
                    const auto stop=moving?atlas.grid.index(Cell::locate(next,geo::depth)):
                        atlas.graph->stops()[edge.to];
                    stroke(cursor,next,strong,water || atlas.water[stop]);
                    cursor=next;
                }
                ++map.connections;
                if (strong) {
                    auto source=camera.project(map.center(flow.from));
                    auto dest=camera.project(map.center(flow.to));
                    if (source.visible) put(art.beacons[0],source.pixel,unit_size*1.7,unit_size*1.7,50,alpha);
                    if (dest.visible) put(art.beacons[3],dest.pixel,unit_size*1.7,unit_size*1.7,50,alpha);
                }
            }
            if (!projected.visible) continue;
            // Smaller markers for unselected parties preserve settlement picking.
            if (!trace && camera.zoom()>15.8) continue;
            const auto d=(strong?9.:trace?5.:3.)*unit_size;
            put(art.inks[0],projected.pixel,d+2,d+2,51,alpha,true,token);
            put(art.inks[trace?7:5],projected.pixel,d,d,52,alpha,true,token,0);
            if (trace) put(art.inks[5],projected.pixel,d*.5,d*.5,53,alpha,true,token,0);
            ++convoy_marks;
        }
    }
    void draw_route(double seconds) {
        drawn_route_points=trial_marks=retired_marks=0;
        if (!route_line || !chart.enabled || !chart.report) return;
        const auto& report=*chart.report;
        const auto& current=report.paths[chart.stage];
        const auto& reference=report.paths.front();
        const auto opacity=terrain::ramp(9.3,10.9,camera.zoom());
        if (opacity<=0) return;
        const auto size=camera.viewport();
        const auto unit_size=std::clamp(std::round(size.height/880.),1.,3.);
        auto stroke=[&](const survey::Trace& trace,bool historic) {
            if (!trace.found()) return;
            for (std::size_t i=1;i<trace.points.size();++i) {
                const auto a=camera.project(trace.points[i-1]),b=camera.project(trace.points[i]);
                if (a.facing<0 || b.facing<0 ||
                    (a.pixel.x<-10 && b.pixel.x<-10) || (a.pixel.y<-10 && b.pixel.y<-10) ||
                    (a.pixel.x>size.width+10 && b.pixel.x>size.width+10) ||
                    (a.pixel.y>size.height+10 && b.pixel.y>size.height+10)) continue;
                auto v=b.pixel-a.pixel;
                const auto d=std::hypot(v.x,v.y);
                auto steps=std::clamp(static_cast<int>(std::ceil(d/(unit_size*(historic?7.:1.45)))),1,4096);
                for (int j=0;j<steps;++j) {
                    auto at=a.pixel+v*(static_cast<double>(j)/steps);
                    if (historic) {
                        put(art.inks[0],at,4*unit_size,4*unit_size,37,.87*opacity);
                        put(art.inks[8],at,2*unit_size,2*unit_size,38,opacity);
                    } else {
                        put(art.inks[0],at,5*unit_size,5*unit_size,39,.94*opacity);
                        put(art.inks[9],at,3*unit_size,3*unit_size,40,opacity);
                    }
                    ++drawn_route_points;
                }
            }
        };
        if (chart.stage && reference.points!=current.points) stroke(reference,true);
        stroke(current,false);
        if (camera.zoom()<16.5 && current.stops.size()<=100) {
            for (auto p:current.stops) {
                auto a=camera.project(p);
                if (a.visible) put(art.beacons[1],a.pixel,unit_size,unit_size,41,opacity);
            }
        }
        if (chart.delivery) {
            // One square per co-located wave, including committed journeys
            // on corridors which are now closed to new admissions.
            const auto& run=*chart.delivery;
            LinkId last=no_link;
            Tick entered=0,due=0;
            for (auto& j:run.active) {
                if (j.stage!=Stage::moving ||
                    (last==j.link && entered==j.entered && due==j.due)) continue;
                last=j.link;
                entered=j.entered;
                due=j.due;
                auto p=camera.project(chart.moving(j));
                if (!p.visible) continue;
                const auto retired=!run.sim.traffic().network().links()[j.link].passage.capacity;
                const auto side=unit_size*(retired?5.:4.);
                put(art.inks[0],p.pixel,side+2.,side+2.,42,opacity);
                put(art.inks[retired?8:15],p.pixel,side,side,43,opacity,true,0,0);
                if (retired) ++retired_marks;
                ++trial_marks;
            }
        } else if (current.points.size()>=2) {
            // Direction indicator when no shipments are running.
            const auto f=std::fmod(seconds/5.,1.)*static_cast<double>(current.points.size()-1);
            auto i=std::min(current.points.size()-2,static_cast<std::size_t>(f));
            const auto t=f-static_cast<double>(i);
            auto spot=camera.project(unit(current.points[i]*(1.-t)+current.points[i+1]*t));
            if (spot.visible) put(art.beacons[0],spot.pixel,unit_size*1.6,unit_size*1.6,42,opacity);
        }
        for (auto index:{report.selected.a,report.selected.b}) {
            auto spot=camera.project(chart.center(index));
            if (spot.visible) {
                const bool end=index==report.selected.b;
                put(art.beacons[end?3:0],spot.pixel,2.5*unit_size,2.5*unit_size,44,opacity);
                put(art["marker"],spot.pixel+Point{0,-6*unit_size},unit_size,unit_size,45,opacity);
                if (chart.delivery) {
                    const auto& sim=chart.delivery->sim;
                    const auto amount=end?sim.delivered:sim.total()-sim.dispatched;
                    const auto origin=spot.pixel+Point{0,-36*unit_size};
                    const auto width=50*unit_size;
                    const auto fill=std::round(width*amount/sim.total());
                    put(art.inks[0],origin,width+4.,7*unit_size,46,opacity);
                    if (fill) put(art.inks[end?15:9],origin+Point{.5*(fill-width),0},
                        fill,3*unit_size,47,opacity,true,0,0);
                }
            }
        }
    }
    struct Editor {
        bool active{},hover{},dirty{},flying{},hide_guide{};
        U32 site{},style{},moving{};
        Point cursor{};
        Placement result{PlacementError::invalid};
        bool routes=false;
        U64 effort=UINT64_MAX;
        std::vector<U32> steps;
    } editor;
    Village* worksite() {
        if (!editor.active || editor.flying || editor.site>=ports.size() || camera.zoom()>2.8) return nullptr;
        const auto where=ports[editor.site].anchor;
        if (length(camera.frame().center()-where)*camera.radius()>450.) return nullptr;
        return cache.get(art,where,editor.site);
    }
    // Local, reversible study. Its clock is driven by the viewer, never
    // by surface visibility, and never advances a live world.
    std::optional<visits::Trial> trial;
    bool start_visits() {
        auto* site=worksite();
        if (!site) return false;
        trial.emplace(visits::open(*site));
        return true;
    }
    void revise_visits(Village& site) {
        if (!trial) return;
        if (!site.paths) site.update_access();
        trial->revise(site.paths->cells());
    }
    visits::Suggestion add_well() {
        auto* site=worksite();
        if (!site || !trial) return {};
        auto choice=visits::suggest(*site,*trial);
        if (!choice.edit || !cache.apply(art,editor.site,*choice.edit)) return {};
        editor.dirty=true;
        editor.moving=0;
        selected=village_id+editor.site*Village::slots+static_cast<U32>(choice.edit->id());
        revise_visits(*site);
        if (trial->now() || trial->paused) trial->restart();
        return choice;
    }
    U32 trial_people{},trial_clusters{},trial_lines{};
    std::vector<Point> visit_positions;
    void draw_visits(const Village& site) {
        if (!trial || !trial->now()) return;
        const auto& sim=trial->plan;
        const auto& flow=sim.flow;
        const auto cells=flow.field().cells();
        const auto labels=flow.field().labels();
        const auto tick=flow.now()-1;
        const auto s=native*camera.pixels_per_metre();
        const auto v=camera.viewport();
        visit_positions.resize(flow.slots());
        if (grouped) crowd.begin(std::max(1.4,s*9.),std::max(1.,s*7.));
        const auto position=[&](U32 i) {return camera.project(site.foot(i)).pixel;};
        auto draw_person=[&](VisitId id) {
            const auto& trip=*flow.find(id);
            const bool moving=trip.stage==VisitStage::moving;
            const auto key=draw(481,id,1,0);
            const auto color=static_cast<U32>(key%5);
            const auto palette=color?3+color*3+lighting:lighting;
            const auto pose=(moving?static_cast<U32>((id+tick)%5):2u)+
                (moving && position(trip.to).x<position(trip.cell).x?5u:0u)+
                (key%3==0?10u:0u);
            const auto& set=key%4==1?walkers:townsfolk;
            // Don't steal building or road picks from the editor.
            put(set[pose],visit_positions[id],s,s,11,1.,true,0,palette);
            ++trial_clusters;
        };
        for (VisitId id=0;id<flow.slots();++id) if (auto* trip=flow.find(id)) {
            auto p=position(trip->cell);
            const auto key=draw(3012,id,2,0);
            auto jitter=[](U64 a){return static_cast<double>(a&255)/255.-.5;};
            if (trip->stage==VisitStage::moving) {
                const auto duration=static_cast<double>(trip->due-trip->entered);
                const auto time=static_cast<double>(tick-trip->entered)+trial->fraction;
                p=p+(position(trip->to)-p)*std::clamp(time/duration,0.,1.);
            }
            p=p+Point{jitter(key)*13*s,jitter(key>>8)*6*s};
            if (p.x<-24*s || p.y<-4*s || p.x>v.width+24*s || p.y>v.height+40*s) continue;
            visit_positions[id]=p;
            ++trial_people;
            if (grouped) static_cast<void>(crowd.add(p.x,p.y,id));
            else draw_person(id);
        }
        if (grouped) for (auto group:crowd.groups()) draw_person(group.key);
        // Mark only material queues. A blocked door gets a mark even
        // for one resident. Each bar represents the queue on one cell.
        for (U32 i=0;i<cells.size();++i) {
            const auto n=flow.queue_size(i);
            if (!n || (n<3 && labels[i].reachable())) continue;
            const auto p=position(i)+Point{0,-17.*s};
            const auto size=std::clamp(s,.75,2.);
            const auto span=(5+std::min(n,20u))*size;
            put(art.inks[0],p,span+4.,6*size,44,.94);
            put(art.inks[labels[i].reachable()?9:7],p,span,3*size,45);
            ++trial_lines;
        }
    }
    U32 object_at(Point p) {
        if (p.x<0 || p.y<0) return 0;
        const auto hit=pick(static_cast<U32>(p.x),static_cast<U32>(p.y));
        if ((hit&kind)!=village_id || (hit&number)/Village::slots!=editor.site) return 0;
        return hit%Village::slots;
    }
    bool edit_at(Point pixel,bool move,bool erase) {
        auto* site=worksite();
        if (!site) return false;
        if (move || erase) {
            const auto item=object_at(pixel);
            if (!site->editable(item)) return false;
            if (!erase) {
                editor.moving=item;
                selected=village_id+editor.site*Village::slots+item;
                return true;
            }
            auto old=*site->plan.find(item);
            if (!cache.apply(art,editor.site,{old,std::nullopt})) return false;
            selected=0;
        } else {
            auto edit=site->proposal(camera,pixel,editor.style,editor.moving);
            if (!edit || !cache.apply(art,editor.site,*edit)) return false;
            selected=village_id+editor.site*Village::slots+static_cast<U32>(edit->id());
        }
        editor.dirty=true;
        editor.moving=0;
        revise_visits(*site);
        return true;
    }
    bool history(bool forward) {
        auto* site=worksite();
        if (!site || !cache.history(art,editor.site,forward)) return false;
        revise_visits(*site);
        editor.dirty=true;
        editor.moving=selected=0;
        return true;
    }
    void guide() {
        editor.hover=false;
        editor.effort=UINT64_MAX;
        editor.steps.clear();
        auto* site=worksite();
        if (!site) return;
        draw_visits(*site);
        if (editor.hide_guide) return;
        if (editor.routes) {
            editor.effort=site->walk(camera,editor.cursor,editor.steps);
            const auto scale=std::clamp(camera.pixels_per_metre()*.67,2.,8.);
            auto& trail=editor.steps;
            for (std::size_t i=0;i<trail.size();++i) {
                auto p=camera.project(site->foot(trail[i])).pixel;
                if (i) {
                    auto previous=camera.project(site->foot(trail[i-1])).pixel;
                    for (int j=1;j<5;++j) {
                        auto q=p+(previous-p)*(j/5.);
                        put(art.inks[0],q,scale+2,scale+2,56,.9);
                        put(art.inks[9],q,scale,scale,57);
                    }
                }
                put(art.inks[0],p,scale+3,scale+3,56);
                put(art.inks[5],p,scale+1,scale+1,57);
                if (!i || i+1==trail.size())
                    put(art.beacons[i+1==trail.size()?0:3],p,1.7,1.7,58);
            }
        }
        auto proposal=site->proposal(camera,editor.cursor,editor.style,editor.moving);
        if (!proposal) return;
        editor.hover=true;
        editor.result=site->preview(*proposal);
        const auto& plot=proposal->after->plot;
        auto preview=site->geometry(art,*proposal->after);
        const auto center=camera.project(preview.anchor).pixel;
        const auto s=native*camera.pixels_per_metre();
        const bool valid=editor.result.accepted();
        if (valid) put(preview.sprite,center,s*preview.size,s*preview.size,54,.67);
        const auto w=static_cast<int>(plot.width),h=static_cast<int>(plot.height);
        for (int j=-2;j<h+2;++j) for (int i=-2;i<w+2;++i) {
            auto at=Village::cell.anchor(site->frame,camera.radius(),{plot.x+i,plot.y+j});
            bool inside=i>=0 && j>=0 && i<w && j<h;
            const auto pos=camera.project(at).pixel;
            put(art.guides[inside?(valid?1:2):0],pos,s,s,55,inside?.96:.32);
        }
    }
    void mark_guide() {
        if (!markings.preview) return;
        auto target=camera.pick(editor.cursor);
        if (!target) return;
        const auto frame=Frame(*target);
        const auto angle=marks::angle_for(camera,markings.size);
        const auto center=frame.center()*std::cos(angle);
        for (U32 i=0;i<64;++i) {
            const auto t=i*tau/64;
            const auto d=(frame.right()*std::cos(t)+frame.up()*std::sin(t))*std::sin(angle);
            const auto p=camera.project(center+d);
            if (!p.visible) continue;
            put(art.inks[0],p.pixel,4,4,58,.85);
            put(art.inks[marks::inks.at(markings.ink)],p.pixel,2,2,59);
        }
    }
    bool prime_terrain() {
        tide.change(stream,chart.coast(),chart.stage);
        return stream.prime(camera,[this](U32 slot,auto data){gpu.upload(slot,data);});
    }
    void draw_terrain(U32 issue,U32 uploads,std::span<const Camera> path) {
        gpu.begin(rgba(0x0e1932));
        tide.change(stream,chart.coast(),chart.stage);
        if (path.empty() && (stream.stats().fallbacks || !stream.stats().draws)) path={&camera,1};
        auto pages = stream.update_path(camera,issue,uploads,
            [&](U32 slot,auto data){gpu.upload(slot,data);},path);
        d3d11::Lighting light;
        light.palette = 3 + lighting;
        light.shading = static_cast<float>(terrain::ramp(12.,17.1,camera.zoom()));
        light.atmosphere = light.shading;
        if (ring_enabled) {
            light.ring.normal={-.245,.895,.36};
            light.ring.inner=1.16f;
            light.ring.outer=1.87f;
            light.ring.opacity=.87f*static_cast<float>(terrain::ramp(15.75,17.15,camera.zoom()));
            light.ring.tint=rgba(0xffebcd);
        }
        gpu.surface(camera,pages,light);
    }
    void render(double seconds, U32 issue=32, U32 uploads=24,
                const TrafficFrame* state=nullptr, double interpolation=0,
                std::span<const Camera> path={},const city::StreetFrame* street=nullptr,
                FrameTrace* trace=nullptr) {
        require(!state || !street,"two traffic experiments in one frame");
        if (state && state->capital) street=&*state->capital;
        draw_terrain(issue,uploads,path);
        if (trace) trace->split(gpu);
        batch.begin(camera.viewport().width,camera.viewport().height);
        serial = 0;
        pointer.reset();
        team_visible=false;
        convoy_marks=trail_dots=0;
        local_markers=local_members=local_queued=0;
        map.update(state,camera.zoom());
        represented=figures=selected_group=on_boats=0;
        if (street) streets.collect(*this,*street,interpolation);
        if (trace) trace->split(gpu,false);
        city_layer.draw(gpu,city_site.view,camera,lighting,state && state->ferry.mode,
            block_id,selected,mip_filter,street?streets.sorted():std::span<const pixels::Sprite>{},
            street?streets.reveal:std::nullopt);
        if (trace) trace->split(gpu);
        if (city_layer.stats.selected) pointer=city_layer.stats.selected;
        else if ((selected&kind)==block_id) {
            if (const auto* r=city_site.plan.find(selected&number)) pointer=city_layer.marker(camera,*r);
        }
        draw_scene(seconds);
        traffic_view(state,interpolation,seconds,street);
        if (state && !chart.enabled) {
            mark_tracked(*state,interpolation);
            const auto active=(selected&kind)==district_id?selected&number:UINT32_MAX;
            map.draw(camera,state->regions,active,[&](Point p,double d,U32 ink,double a,
                                                      U32 id,bool primary) {
                auto key=id==UINT32_MAX?0u:district_id+id;
                const U32 base=primary?46u:41u;
                if (state->local) {
                    // Keep a faint population layer under active catchments.
                    const auto r=std::clamp(d*.33,1.25,4.);
                    put(art.inks[5],p,r,r,base,a*.29,true,key);
                } else if (d<=2.) {
                    put(art.inks[0],p,d+1,d+1,base,a*.75);
                    put(art.inks[ink],p,d,d,base+1,a);
                } else {
                    const auto scale=std::max(1.,std::round(camera.viewport().height/960.));
                    const auto slot=ink==15?0u:ink==4?1u:ink==9?2u:3u;
                    put(art.beacons[slot],p,scale,scale,base+1,a,true,key);
                }
            });
            if (state->local) draw_shifts(state->local,interpolation);
            convoys(state->regions,interpolation);
        }
        draw_route(seconds);
        highlight();
        trial_people=trial_lines=trial_clusters=0;
        if (editor.active) guide();
        if (markings.active()) mark_guide();
        gpu.sprites(batch.finish());
        if (trace) trace->split(gpu);
    }
};
} // namespace lab
