#pragma once
#include "art.hpp"
#include <meridian/tiles.hpp>
#include <meridian/time.hpp>
#include <map>
#include <vector>

namespace lab {
class Vegetation {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    struct Plant {
        terrain::Vec anchor;
        const pixels::Region* art;
        double size;
    };
    struct Stand {
        U64 used=0;
        std::vector<Plant> trees;
    };
    std::map<U64,Stand> cache_;
    std::vector<terrain::Cell> cover_;
    U64 frame_=0;

    template<class Exclude>
    void build(Stand& page,terrain::Cell cell,const Art& art,Exclude&& exclude) {
        const auto id=cell.key();
        constexpr U32 side=13;
        for (U32 i=0;i<side*side;++i) {
            const auto x=meridian::draw(1187,id,i,0);
            const double u=(i%side+.15+.7*(x&65535)/65535.)/side;
            const double v=(i/side+.15+.7*((x>>16)&65535)/65535.)/side;
            const auto p=cell.sample(u,v);
            if (exclude(cell,p)) continue;
            const auto base=terrain::sample(p);
            if (base<8 || base>11) continue;
            const auto density=terrain::land_noise(p,73.)+.4*terrain::land_noise(p,24.);
            auto keep=std::clamp(.18+.14*(base-9)+.56*density,.035,.96);
            if (((x>>32)&65535)/65535.>keep) continue;
            const bool shrub=((x>>48)&7)<2;
            const bool pine=(x>>51)%3==0 || p.y>.65;
            const auto size=.56+.37*((x>>56)&255)/255.;
            auto& sprite=shrub?art["bush"]:pine?art["pine"]:art["olive"];
            page.trees.push_back({p,&sprite,size});
            if (density>.45 && !shrub && (x&2))
                page.trees.push_back({cell.sample(u+(u<.5?.018:-.018),v+(v<.5?.018:-.018)),&art["bush"],size});
        }
    }
public:
    template<class Exclude,class Submit>
    void draw(const terrain::Camera& camera,const Art& art,bool sync,Exclude&& exclude,Submit&& submit) {
        const auto fade=1.-terrain::ramp(2.35,3.65,camera.zoom());
        if (!fade) return;
        const auto scale=camera.pixels_per_metre();
        if (!terrain::cover(camera,16,18.*scale,1500,cover_)) return;
        ++frame_;
        auto center=camera.frame().center();
        std::sort(cover_.begin(),cover_.end(),[&](auto a,auto b){
            return dot(a.sample(),center)>dot(b.sample(),center);
        });
        U32 created=0;
        for (auto cell:cover_) {
            const auto id=cell.key();
            auto it=cache_.find(id);
            if (it==cache_.end()) {
                if (!sync && created>=6) continue;
                ++created;
                if (cache_.size()>=1500) {
                    auto oldest=std::min_element(cache_.begin(),cache_.end(),[](auto& a,auto& b){
                        return a.second.used<b.second.used;
                    });
                    cache_.erase(oldest);
                }
                auto& page=cache_[id];
                build(page,cell,art,exclude);
                it=cache_.find(id);
            }
            it->second.used=frame_;
            for (auto& item:it->second.trees) {
                auto p=camera.project(item.anchor);
                if (p.facing>0) submit(*item.art,p.pixel,item.size,fade);
            }
        }
    }
};
} // namespace lab
