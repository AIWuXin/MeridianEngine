#include "check.hpp"
#include <meridian/surface_index.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <random>
#include <stdexcept>
using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;
using Objects=std::map<U64,Anchor>;

constexpr double radius=6'000'000;
void verify(const SurfaceIndex& index,const Objects& ref,const Camera& camera,
            Visibility f,double distance) {
    std::vector<Sight> expected,got;
    std::vector<U64> near_ids,selected;
    const auto size=camera.viewport();
    const auto focus=camera.frame().center();
    for (auto& [id,obj]:ref) {
        if (!(obj.category&f.mask)) continue;
        const auto v=unit(obj.direction);
        if (angle(v,focus)*radius<=distance+1.e-8) near_ids.push_back(id);
        const auto p=camera.project(v,obj.elevation_m);
        const auto r=obj.radius_m*camera.pixels_per_metre();
        const auto margin=r+f.margin_px;
        if (p.facing>=0 && r>=f.min_radius_px && p.pixel.x>=-margin && p.pixel.y>=-margin &&
            p.pixel.x<size.width+margin && p.pixel.y<size.height+margin) expected.push_back({id,p.pixel,r});
    }
    auto stats=index.visible(camera,f,got);
    CHECK(got.size()==expected.size() && stats.matched==expected.size() && stats.tested<=ref.size());
    for (std::size_t i=0;i<got.size();++i) {
        CHECK(got[i].id==expected[i].id && got[i].pixel.x==expected[i].pixel.x &&
              got[i].pixel.y==expected[i].pixel.y && got[i].radius_px==expected[i].radius_px);
    }
    auto near_stats=index.nearby(focus,distance,radius,f.mask,selected);
    CHECK(selected==near_ids && near_stats.matched==selected.size());
}
int main() {
    Objects ref;
    std::mt19937 rng(441);
    auto word=[&](){return static_cast<U32>(rng());};
    auto u=[&](){return word()/static_cast<double>(UINT32_MAX);};
    auto direction=[&](){return Vec{u()-.5,u()-.5,u()-.5};};
    const std::array<Vec,6> centers{Vec{1,1,1},Vec{0,1,0},Vec{1,0,1},Vec{0,-1,0},Vec{-1,1,-1},Vec{0,0,1}};
    std::vector<Anchor> objects;
    for (U32 i=0;i<5000;++i) {
        auto where=i%4?Frame(centers[i%centers.size()]).surface({u()*2000-1000,u()*2000-1000},radius)
                      :direction();
        auto a=Anchor{i,where,1+u()*23,u()*150,1u<<(i%6)};
        objects.push_back(a);
        ref.emplace(i,a);
    }
    objects.push_back({UINT64_MAX,{0,1,0},0});
    ref.emplace(UINT64_MAX,objects.back());
    std::shuffle(objects.begin(),objects.end(),rng);
    SurfaceIndex base(objects);
    CHECK(base.size()==ref.size() && base.pending_edits()==0 && base.bytes()>=ref.size()*sizeof(Anchor));
    CHECK(base.find(UINT64_MAX) && !base.find(5000));
    std::vector<Anchor> edits;
    std::vector<U64> erase;
    for (U32 i=0;i<300;++i) {
        U64 id=i%2?i:5000+i;
        Anchor a{id,direction(),200,800,4};
        edits.push_back(a);
        ref[id]=a;
        erase.push_back(1000+i);
        ref.erase(1000+i);
    }
    auto revised=base.edited(edits,erase);
    CHECK(base.find(1000) && !revised.find(1000) && revised.pending_edits()==600);
    CHECK(!base.find(5000) && revised.find(5000));
    CHECK(revised.size()==ref.size());
    revised=revised.edited(std::array{Anchor{1000,{1,1,0},7}},std::array<U64,1>{5000});
    ref.erase(5000);
    ref.emplace(1000,Anchor{1000,{1,1,0},7});
    auto compact=revised.compacted();
    CHECK(compact.pending_edits()==0 && compact.size()==ref.size());
    for (U32 i=0;i<120;++i) {
        const auto focus=i%5?centers[i%6]:direction();
        Camera camera(radius,{1280,720},{},Frame(focus));
        camera.set_zoom(i%5?u()*19-1.5:17.7);
        Visibility f{i%3?.5:0,u()*32,word()%64};
        const double arc=i%7?u()*2200:radius*std::numbers::pi;
        verify(revised,ref,camera,f,arc);
        verify(compact,ref,camera,f,arc);
    }
    std::vector<U64> ids;
    compact.nearby({0,1,0},0,radius,~0u,ids);
    CHECK(ids.size()==1 && ids[0]==UINT64_MAX);
    THROWS_AS(std::invalid_argument,base.edited({},std::array<U64,1>{500000}));
    THROWS_AS(std::invalid_argument,base.edited(std::array{Anchor{1,{0,0,0},1}}));
    THROWS_AS(std::invalid_argument,base.edited(std::array{Anchor{1,{1,0,0},-1}}));
    THROWS_AS(std::invalid_argument,base.edited(edits,std::array<U64,1>{1}));
    THROWS_AS(std::invalid_argument,compact.nearby({0,1,0},-1,radius,1,ids));
    objects.push_back(objects[0]);
    THROWS_AS(std::invalid_argument,SurfaceIndex(objects));
    SurfaceIndex blank;
    Camera camera(radius,{1,1});
    verify(blank,{},camera,{},3);
    CHECK(blank.edited(std::array{Anchor{1,{0,0,1},1}}).size()==1);
}
