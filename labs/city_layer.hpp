#pragma once
#include "art.hpp"
#include "city_sites.hpp"
#include <meridian/grid_projection.hpp>
#include <numbers>

namespace lab::city {
// The resident GPU image is a projection of the immutable city view.
// Every detail sprite, dirty tile and hit test starts from the same ids.
class CityLayer {
    using Region=pixels::Region;
    using Rect=pixels::Rect;
    static constexpr U32 w=5120,h=2560;
    static constexpr double native=4.*std::numbers::sqrt2/32.;
    static constexpr double bake_scale=.25;
    static constexpr double width=32*bake_scale;
    static constexpr double unit=w/width;
    static constexpr GridWindow domain{{-radius,-radius},{radius-1,radius-1}};
    static constexpr d3d11::LayerMapping mapping{{-unit,0},{unit,-unit},{unit,unit}};
    const Art& art;
    std::array<Region,kinds> shapes;
    std::array<Region,3> lots;
    Region shade,grove,court;
    SiteView cached,shown;
    d3d11::SpriteLayer layer;
    // In the transition band people are symbols, drawn on top of the
    // town. The live urban layer is static whenever no actors enter it.
    // Compare exact projection inputs. Even a subpixel move can change
    // mip transitions, snapping, hit tests or front-to-back order.
    struct ViewKey {
        Vec focus,right,up;
        double radius,scale,compression;
        U32 w,h,prefix,selected;
        pixels::MipFilter filter;
        bool operator==(const ViewKey&) const = default;
    };
    d3d11::ScreenDetail screen;
    std::optional<ViewKey> resolved;
    std::optional<Point> resolved_selection;
    std::vector<d3d11::LayerVertex> mesh;
    std::vector<SiteRecord> candidates;
    pixels::Batch close;
    U32 lamp=UINT32_MAX;
    bool quay{},enabled{};
    // Maximum horizontal/vertical extent from a ground anchor, in
    // reference layer texels. Measured from the catalogue at load time.
    double reach_x{},reach_y{};
    static Point at(Point p) noexcept {
        return {w*.5+(p.x-p.y)*(width*.5),h*.5+(p.x+p.y)*(width*.25)};
    }
    static Point local(double x,double y) noexcept {
        return {(x-w*.5+2*(y-h*.5))/width,(-x+w*.5+2*(y-h*.5))/width};
    }
    static SiteBox window(Rect r,double x,double y) noexcept {
        auto p=local(r.x+.5*r.width,r.y+.5*r.height);
        const auto d=(.5*r.width+x+r.height+2*y)/width+1;
        return {static_cast<int>(std::floor(p.x-d)),static_cast<int>(std::floor(p.y-d)),
            static_cast<int>(std::ceil(p.x+d)),static_cast<int>(std::ceil(p.y+d))};
    }
    void emit(pixels::Batch& batch,const SiteRecord& record,Point p,double s,double squeeze,
              U32 prefix,pixels::MipFilter filter) const {
        const auto k=type(record);
        if (k==inner_street || (quay && record.plot.id==refuge)) return;
        const auto id=static_cast<U32>(record.plot.id);
        const auto size=static_cast<float>(s*scale(record));
        const auto depth=static_cast<std::int32_t>(std::clamp(p.y*64,-2.e9,2.e9));
        const auto ground_layer=road(k)?0u:crop(k)?1u:3u;
        if (!ground(k)) {
            const auto stamp=[&](Region shape,Point origin,double x,double y,U32 z,float opacity){
                batch.add({shape,{z,depth,id},static_cast<float>(origin.x),static_cast<float>(origin.y),
                    static_cast<float>(x),static_cast<float>(y),lamp,opacity,s>=.75,0},
                    art.mips,filter);
            };
            const bool tree=k==olive || k==pine;
            const bool monument=k==crown || k==hall || k==park || k==bastion || gate(k);
            const bool large=k==crown || k==park;
            if (k==crown) stamp(court,p,s*1.25,s*squeeze*1.25,1,1);
            if (!tree && !large && !wall(k) && !gate(k) && id>=street_start) {
                const auto style=k==well?0u:static_cast<U32>(meridian::draw(205,id,1,0)%3);
                const double extent=std::min(record.plot.width,record.plot.height)/3.;
                stamp(lots[style],p,s*extent,s*extent*squeeze,1,1);
            }
            const double ratio=tree?.92:large?2.4:monument?1.25:.91;
            const auto shift=tree?0.:large?12.:5.;
            const auto opacity=tree?.53f:wall(k)?.48f:monument?.4f:.29f;
            stamp(tree?grove:shade,p+Point{shift*s,shift*s*squeeze*.55},s*ratio,
                  s*ratio*squeeze,2,opacity);
        }
        batch.add({shapes[k],{ground_layer,depth,id},static_cast<float>(p.x),
            static_cast<float>(p.y),size,size*static_cast<float>(ground(k)?squeeze:1.),
            lamp,1.f,s>=.75,prefix?prefix+id:0},art.mips,filter);
    }
    // Compute a padded union of footprints in layer pixels. A moved tall
    // roof can expose a previously occluded object behind its old address.
    Rect affected(std::span<const SiteEdit> edits) const {
        double x0=w,y0=h,x1=0,y1=0;
        for (auto& e:edits) for (auto* item:{&e.before,&e.after}) if (*item) {
            const auto& r=**item;
            auto anchor=at(center(r.plot));
            const auto& shape=shapes[type(r)];
            auto size=bake_scale*scale(r);
            auto x=anchor.x-shape.pivot_x*size,y=anchor.y-shape.pivot_y*size;
            const double skirt=type(r)==crown?40.:type(r)==park?32.:18.;
            x0=std::min(x0,std::min(x-2.,anchor.x-skirt));
            y0=std::min(y0,std::min(y-2.,anchor.y-skirt));
            x1=std::max(x1,std::max(x+shape.texels.width*size+2.,anchor.x+skirt));
            y1=std::max(y1,std::max(y+shape.texels.height*size+2.,anchor.y+skirt));
        }
        auto low_x=static_cast<U32>(std::clamp(std::floor(x0),0.,double(w)));
        auto low_y=static_cast<U32>(std::clamp(std::floor(y0),0.,double(h)));
        auto high_x=static_cast<U32>(std::clamp(std::ceil(x1),0.,double(w)));
        auto high_y=static_cast<U32>(std::clamp(std::ceil(y1),0.,double(h)));
        if (high_x<=low_x || high_y<=low_y) return {};
        return {low_x,low_y,high_x-low_x,high_y-low_y};
    }
    void update(d3d11::Renderer& gpu,const SiteView& view,U32 light,bool ferry) {
        const bool all=!layer.bytes() || lamp!=light;
        auto r=Rect{0,0,w,h};
        if (!all) {
            auto changes=view.changes_from(cached);
            if (quay!=ferry) {
                auto pier=view.at(4,68);
                if (pier && pier->plot.id==refuge) changes.push_back({pier,pier});
            }
            if (changes.empty()) {cached=view;quay=ferry;return;}
            r=affected(changes);
        }
        resolved.reset();
        const auto old=lamp;
        const auto prior=quay;
        try {
            lamp=light;quay=ferry;
            if (r.width && r.height) {
                pixels::Batch batch;
                batch.begin(w,h);
                std::vector<SiteRecord> parts;
                const bool rebuild=all || r.width*r.height>w*h/3;
                view.query(rebuild?SiteBox{}:window(r,reach_x,reach_y),parts);
                batch.reserve(parts.size());
                for (auto& item:parts) {
                    const auto pos=at(center(item.plot));
                    require(pos.x>=reach_x && pos.y>=reach_y &&
                            pos.x<=w-reach_x && pos.y<=h-reach_y,"city exceeds layer");
                    emit(batch,item,pos,bake_scale,1.,0,pixels::MipFilter::blend);
                }
                if (rebuild)
                    layer=gpu.bake({w,h},batch.finish());
                else gpu.redraw(layer,r,batch.finish());
            }
            cached=view;
        } catch (...) {
            lamp=old;quay=prior;
            throw;
        }
    }
public:
    struct Counts {
        U32 pages{},returned{},submitted{};
        float detail{};
        std::optional<Point> selected;
        bool reused{};
    } stats;
    bool reuse_detail=true;
    explicit CityLayer(const Art& a):art(a) {
        auto sequence=[&](U32 first,const char* name,U32 length) {
            for (U32 i=0;i<length;++i) shapes[first+i]=art[name+std::to_string(i)];
        };
        sequence(house,"villa",8);
        sequence(farm,"field",3);
        sequence(row,"row",4);
        sequence(wall_x,"wall",2);
        sequence(gate_x,"gate",2);
        shapes[pine]=art["pine"]; shapes[olive]=art["olive"];
        shapes[hall]=art["hall"]; shapes[stall]=art["stall"];
        shapes[well]=art["well"]; shapes[park]=art["court"];
        shapes[crown]=art["crown"]; shapes[bastion]=art["bastion"];
        shapes[street]=art["road1"]; shapes[avenue]=art["road0"];
        shapes[trail]=art["road2"]; shapes[inner_street]=shapes[street];
        for (U32 i=0;i<3;++i) lots[i]=art["lot"+std::to_string(i)];
        shade=art["shade"];grove=art["grove"];court=art["forecourt"];
        reach_x=42.;reach_y=42.;
        for (auto& shape:shapes) {
            auto x=double(shape.pivot_x),y=double(shape.pivot_y);
            reach_x=std::max(reach_x,2.+1.4*bake_scale*std::max(x,shape.texels.width-x));
            reach_y=std::max(reach_y,2.+1.4*bake_scale*std::max(y,shape.texels.height-y));
        }
    }
    void discard() noexcept {
        layer=d3d11::SpriteLayer{};
        screen=d3d11::ScreenDetail{};
        resolved.reset();
        cached=SiteView{};
        lamp=UINT32_MAX;
    }
    U64 bytes() const noexcept {return layer.bytes();}
    U64 screen_bytes() const noexcept {return screen.bytes();}
    void prime(d3d11::Renderer& gpu,const SiteView& view,U32 light=0,bool ferry=false) {
        update(gpu,view,light,ferry);
    }
    void draw(d3d11::Renderer& gpu,const SiteView& view,const Camera& cam,U32 light,bool ferry,
              U32 prefix,U32 selected,pixels::MipFilter filter=pixels::MipFilter::blend,
              std::span<const pixels::Sprite> actors={},std::optional<pixels::Cutaway> reveal={}) {
        enabled=false;
        stats={};
        const double ppm=cam.pixels_per_metre(),s=native*ppm;
        const auto size=cam.viewport();
        const auto alpha=static_cast<float>(terrain::ramp(.008,.064,32.*s));
        if (!(alpha>0.)) return;
        const GridProjection projection(cam,terrain::crossing_frame,grid);
        const auto visible=projection.window(domain,{reach_x*s/bake_scale,reach_y*s/bake_scale});
        if (visible.empty()) return;
        update(gpu,view,light,ferry);
        enabled=true;
        shown=view;
        const float detail=static_cast<float>(terrain::ramp(9.,15.,32.*s));
        stats.detail=detail;
        const auto& f=cam.frame();
        const ViewKey key{f.center(),f.right(),f.up(),cam.radius(),ppm,cam.compression(),
                          size.width,size.height,prefix,selected,filter};
        const bool retain=detail>0 && detail<1 && actors.empty() && !reveal && reuse_detail;
        if (retain && resolved==key) {
            gpu.composite_resolved(layer,mesh,alpha,detail,screen);
            stats.selected=resolved_selection;
            stats.reused=true;
            return;
        }
        // A new batch also replaces the CPU side of the pick buffer.
        resolved.reset();
        std::span<const pixels::Instance> sprites;
        std::optional<pixels::CutawayPass> pass;
        if (detail>0) {
            close.begin(size.width,size.height);
            const auto a=visible.first,b=visible.last;
            stats.pages=view.query({a.x,a.y,b.x,b.y},candidates).pages;
            stats.returned=static_cast<U32>(candidates.size());
            for (auto& r:candidates) {
                if (type(r)==inner_street) continue;
                auto loc=projection.project(center(r.plot));
                if (loc.facing<0) continue;
                auto point=loc.pixel;
                const auto before=close.visible();
                emit(close,r,point,s,cam.compression()*2.,prefix,filter);
                if (selected==prefix+r.plot.id && close.visible()>before)
                    stats.selected=point+Point{0,-10.-shapes[type(r)].pivot_y*scale(r)*s};
            }
            for (const auto& actor:actors) close.add(actor,art.mips,filter);
            if (reveal && detail>=1.f) {
                pass=close.finish(*reveal);
                sprites=pass->instances;
            } else sprites=close.finish();
            stats.submitted=static_cast<U32>(sprites.size());
        }
        if (pass) {
            gpu.cutaway(*pass);
        } else if (detail>=1.f) {
            gpu.sprites(sprites);
        } else {
            d3d11::project_layer(projection,mapping,8,8,mesh);
            if (detail>0 && reuse_detail) {
                gpu.resolve_detail(screen,sprites);
                gpu.composite_resolved(layer,mesh,alpha,detail,screen);
                if (retain) {
                    resolved_selection=stats.selected;
                    resolved=key;
                }
            } else gpu.composite(layer,mesh,alpha,detail,sprites);
        }
    }
    U32 pick(const Camera& cam,U32 prefix,U32 x,U32 y) const {
        if (!enabled) return 0;
        if (stats.detail>.35f) {
            if (auto hit=close.pick(x,y,art.view())) return hit->token;
        }
        if (cam.pixels_per_metre()*grid.metres<.12) return 0;
        auto xy=grid.pick(cam,terrain::crossing_frame,{x+.5,y+.5});
        if (!xy) return 0;
        if (auto r=shown.at(xy->x,xy->y);r && !(quay && r->plot.id==refuge))
            return prefix+static_cast<U32>(r->plot.id);
        return 0;
    }
    std::optional<Point> marker(const Camera& cam,const SiteRecord& r) const {
        if (!enabled || (quay && r.plot.id==refuge) || cam.pixels_per_metre()*grid.metres<.12)
            return {};
        const auto q=cam.project(terrain::crossing_frame.surface(grid.offset(center(r.plot)),cam.radius()));
        if (!q.visible) return {};
        return q.pixel+Point{0,-10.-shapes[type(r)].pivot_y*scale(r)*native*cam.pixels_per_metre()};
    }
};
} // namespace lab::city
