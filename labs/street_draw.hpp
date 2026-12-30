#pragma once
#include "street_frame.hpp"
#include "art.hpp"
#include <meridian/grid_projection.hpp>
#include <meridian/clusters.hpp>

namespace lab::city {
inline Frame street_focus(Point address,double lift=0) {
    auto p=grid.offset(address)+Point{0,lift};
    return Frame{terrain::crossing_frame.surface(p,terrain::radius),terrain::crossing_frame.up()};
}

// Detailed actors enter the same depth order as the trees and houses.
// Smaller symbols and the selected person's outline stay above that layer.
// No agent state, queue order or clock depends on the chosen representation.
class StreetDraw {
    std::vector<pixels::Sprite> items;
    struct Line {U32 count=0,first=UINT32_MAX;};
    std::vector<Line> waiting;
    static constexpr std::array<unsigned,10> glyph{
        075557,026227,071747,071717,055711,074717,074757,071111,075757,075717
    };
    template<class Scene>
    static void badge(Scene& scene,Point p,U32 count,U32 token,double fade) {
        const auto size=std::max(2.,std::round(scene.camera.viewport().height/540.));
        const auto digits=std::to_string(count);
        const double box=(static_cast<double>(digits.size())*4.+3.)*size;
        auto q=p+Point{0,-5.*size};
        auto ink=[&](U32 color,Point xy,double x,double y,U32 layer) {
            scene.put(scene.art.inks[color],xy,x,y,layer,fade,true,token);
        };
        ink(0,q,box+size*2,10.*size,32);
        ink(6,q,box,8.*size,33);
        ink(7,q+Point{0,-4*size},box,size,34);
        double left=q.x-box*.5+2.5*size;
        for (char c:digits) {
            auto bit=glyph[c-'0'];
            for (int i=0;i<15;++i) if (bit&(1u<<(14-i)))
                ink(5,{left+(i%3)*size,q.y+(i/3-2)*size},size,size,34);
            left+=4*size;
        }
    }
public:
    U32 queued{},accounted{};
    std::optional<pixels::Cutaway> reveal;
    std::span<const pixels::Sprite> sorted() const noexcept {return items;}
    template<class Scene>
    void collect(Scene& scene,const StreetFrame& frame,double phase) {
        items.clear();
        reveal.reset();
        queued=accounted=0;
        const auto& cam=scene.camera;
        const auto view=cam.viewport();
        const double size=Scene::native*cam.pixels_per_metre();
        const double tile=size*32.;
        const double fade=terrain::ramp(.28,1.8,tile);
        const double person=terrain::ramp(15.,23.,tile);
        const GridProjection projection(cam,terrain::crossing_frame,grid);
        const auto chosen=(scene.selected&Scene::kind)==Scene::street_id?
            scene.selected&Scene::number:UINT32_MAX;
        if (chosen<frame.residents()) {
            const auto center=projection.project(frame.where(chosen,phase));
            if (center.visible) scene.pointer=center.pixel+Point{0,-12.};
        }
        if (fade==0.) return;
        const auto margin=std::max(10.,40.*size);
        const auto box=projection.window({{-radius,-radius},{radius-1,radius-1}},{margin,margin});
        if (box.empty()) return;
        const double t=std::clamp(phase,0.,1.);
        const auto ink=scene.lighting;
        auto stamp=[&](pixels::Region artwork,Point p,U32 layer,U32 bank,double alpha,U32 token) {
            const auto depth=static_cast<std::int32_t>(std::clamp(p.y*64,-2.e9,2.e9));
            items.push_back({artwork,{layer,depth,token},static_cast<float>(p.x),
                static_cast<float>(p.y),static_cast<float>(size),static_cast<float>(size),
                bank,static_cast<float>(alpha),true,token});
        };
        if (tile>=15.) {
            for (int y:{-62,2}) {
                auto position=projection.project({0,double(y)});
                if (position.facing<=0) continue;
                auto p=position.pixel;
                const auto token=Scene::bridge_id+(y==2?24:8);
                stamp(scene.art["span"],p,2,ink,1.,token);
                stamp(scene.art["rail"],p,4,ink,1.,token);
                if (frame.closed && y==2) stamp(scene.art["barrier"],p,4,ink,1.,token);
            }
        }
        if (frame.active.empty()) return;
        auto& groups=scene.crowd;
        waiting.clear();
        if (scene.grouped) {
            const auto dx=std::max(5.,size*10.),dy=std::max(4.,size*6.);
            if (frame.active.size()>=2048) groups.begin_view(dx,dy,view.width,view.height,margin);
            else groups.begin(dx,dy);
        }
        const auto actor=[&](U32 k,Point p,U32 count,Line line) {
            const auto queue=line.count;
            const auto& m=frame.active[k];
            const auto token=Scene::street_id+m.id;
            const bool watch=m.id==chosen;
            ++scene.figures;
            accounted+=count;
            queued+=queue;
            if (watch) scene.selected_group=count;
            if (person<1.) {
                double extent=std::clamp(std::log2(1.+count)*.5+size*3.,1.25,5.);
                if (queue) extent=std::max(extent,2.6);
                if (watch) extent=std::max(extent,5.);
                auto strength=fade*(1.-person);
                if (!watch && !queue) strength*=.39+.36*terrain::ramp(5.,18.,tile);
                if (queue || watch || count>2)
                    scene.put(scene.art.inks[0],p,extent+2,extent+2,16,strength*.85,true,token);
                auto color=watch?9u:queue?7u:15u;
                scene.put(scene.art.inks[color],p,extent,extent,17,strength,true,token);
            }
            if (person>0.) {
                const auto hash=draw(42,m.id,5,0);
                bool left=m.queued()?bool(hash&1):m.dx<m.dy;
                const U32 pose=m.queued()?2u:(m.id+2*frame.tick+static_cast<U32>(t*2))%5;
                const auto cut=pose+(left?5:0)+((hash>>2)%4)*10;
                const auto coat=static_cast<U32>((hash>>9)%5);
                const auto palette=coat?3+coat*3+ink:ink;
                const auto& row=scene.pedestrians;
                if (watch) {
                    // The outline and pointer stay legible. Reveal the
                    // actual street under the nearest roofs, including the
                    // traveler's feet, at the image's native pixel pitch.
                    const auto depth=static_cast<std::int32_t>(std::clamp(p.y*64,-2.e9,2.e9));
                    const auto pitch=static_cast<float>(std::max(1.,std::round(size)));
                    reveal=pixels::Cutaway{{3,depth,token},static_cast<float>(std::round(p.x)),
                        static_cast<float>(std::round(p.y-6.5*size)),static_cast<float>(10.*size),
                        static_cast<float>(23.*size),pitch,static_cast<float>(1.-.96*person)};
                    scene.traveler(row[cut],p,size,23,person,token,palette);
                } else stamp(row[cut],p,3,palette,person,token);
            }
            if (queue>=12 && tile>=18.) {
                auto label=p+Point{0,-21.*size-(watch?30.:0.)};
                // The work meter is centered just above the selection.
                // Move the count to one side, leaving a gap around both.
                if (watch && frame.team.goal) {
                    const auto unit=std::clamp(std::round(view.height/480.),1.,3.);
                    const auto shift=20.*unit+(3.+2.*std::to_string(queue).size())*
                        std::max(2.,std::round(view.height/540.));
                    label.x+=p.x<view.width*.5?shift:-shift;
                }
                auto original=scene.pointer;
                // A moving representative may share the screen cluster with
                // a queue. Pick an actual waiter when its number is clicked.
                const auto waiter=frame.active[line.first].id;
                badge(scene,label,queue,Scene::street_id+waiter,terrain::ramp(18.,26.,tile));
                scene.pointer=original;
            }
        };
        auto add=[&](U32 k) {
            const auto& motion=frame.active[k];
            auto xy=motion.at(t);
            // A narrow lane on either side, fading into the exact node
            // at grid intersections. Nobody waits in the channel.
            if (!motion.queued() && motion.id!=chosen && person>0.) {
                const double value=motion.dx?xy.x:xy.y;
                const double u=value-std::floor(value);
                const double lane=person*u*(1.-u)*.84;
                if (motion.dx) xy.y+=std::copysign(lane,motion.dx);
                else xy.x-=std::copysign(lane,motion.dy);
            }
            if (xy.x<box.first.x-1. || xy.x>box.last.x+1. ||
                xy.y<box.first.y-1. || xy.y>box.last.y+1.) return;
            const auto mark=projection.project(xy);
            auto p=mark.pixel;
            if (mark.facing<0 || p.x < -margin || p.x>view.width+margin ||
                    p.y < -margin || p.y>view.height+margin) return;
            ++scene.represented;
            const U32 q=motion.queued()?1u:0u;
            if (scene.grouped) {
                auto group=groups.add(p.x,p.y,k);
                if (group==waiting.size()) waiting.emplace_back();
                auto& line=waiting[group];
                if (q && !line.count++) line.first=k;
            } else actor(k,p,1,{q,k});
        };
        const auto first=frame.find(chosen);
        if (first && scene.grouped) add(static_cast<U32>(first-frame.active.data()));
        for (U32 k=0;k<frame.active.size();++k)
            if (!scene.grouped || frame.active[k].id!=chosen) add(k);
        if (scene.grouped) {
            U32 i=0;
            for (auto& item:groups.groups()) actor(item.key,{item.x,item.y},item.count,waiting[i++]);
            require(groups.submitted()==scene.represented,"lost street observations");
        }
        require(accounted==scene.represented && queued<=frame.count.queued,"lost street group members");
    }
};
} // namespace lab::city
