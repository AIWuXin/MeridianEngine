#include "check.hpp"
#include <meridian/surface_index.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <random>

namespace {
using namespace meridian::planet;
using Id=std::uint64_t;
using U=std::uint32_t;
constexpr double radius=7000000.0;
void axes() {
    SurfaceIndex world({{9,{-1,0,.01},1,0,1},{7,{-1,0,-.01},3,0,1},
                        {3,{0,1,0},0,0,2},{4,{0,-1,0},0,0,2},{5,{1,0,0},2,0,1}},6);
    std::vector<Id> ids;
    std::vector<NearestAnchor> hits;
    CHECK(world.nearest({-1,0,0},2,radius,~0u,hits).matched==2);
    CHECK(hits[0].id==7 && hits[1].id==9 && hits[0].arc_m==hits[1].arc_m);
    CHECK(world.nearest({-1,0,0},0,radius,1,hits).matched==0 && hits.empty());
    CHECK(world.nearest({0,1,0},10,radius,2,hits).matched==2);
    CHECK(hits[0].arc_m==0 && hits[1].arc_m==radius*std::numbers::pi);
    const std::array<SurfacePlane,3> seam{{{{-1,0,0},.97},{{-.02,0,1}},{{-.02,0,-1}}}};
    CHECK(world.region(seam,1,ids).matched==2 && ids==std::vector<Id>{7,9});
    CHECK(world.region({},2,ids).matched==2 && ids==std::vector<Id>{3,4});
    CHECK(world.region(std::array{SurfacePlane{{0,1,0},1}},2,ids).matched==1 && ids[0]==3);
    CHECK(world.region(std::array{SurfacePlane{{0,1,0},0}},~0u,ids).matched==4);
    const auto moved=world.edited(std::array{Anchor{7,{0,1,0},1,0,2}},std::array<Id,1>{4});
    CHECK(moved.revision()==7 && moved.compacted().revision()==7 && world.revision()==6);
    CHECK(moved.nearest({0,1,0},8,radius,2,hits).matched==2 && hits[0].id==3 && hits[1].id==7);
    CHECK(moved.region(seam,1,ids).matched==1 && world.region(seam,1,ids).matched==2);
    THROWS_AS(std::invalid_argument,world.nearest({1,0,0},3,-1,1,hits));
    THROWS_AS(std::invalid_argument,world.region(std::array{SurfacePlane{{1,0,0},1.1}},2,ids));
    THROWS_AS(std::invalid_argument,world.region(std::array{SurfacePlane{{0,0,0},0}},2,ids));
    THROWS_AS(std::overflow_error,SurfaceIndex({},UINT64_MAX).edited(std::array{Anchor{1,{1,0,0},1}}));
}
void random_queries() {
    std::mt19937 rng(91);
    auto value=[&](){return double(rng())/2147483648.-1.;};
    auto point=[&](){return Vec{value(),value(),value()};};
    auto make=[&](Id id){return Anchor{id,point(),1,0,1u<<(rng()%3)};};
    std::map<Id,Anchor> rows;
    std::vector<Anchor> base;
    for (Id i=0;i<1500;++i) {
        base.push_back(make(i));
        rows[i]=base.back();
    }
    SurfaceIndex index(base);
    for (U t=0;t<240;++t) {
        const auto erase=t+1000;
        rows.erase(erase);
        auto item=make(rng()%950);
        rows[item.id]=item;
        auto added=make(1710+t);
        rows[added.id]=added;
        index=index.edited(std::array{item,added},std::array<Id,1>{erase});
        if (t%32==0) index=index.compacted();
        if (t%50==0) {
            std::vector<Anchor> raw;
            for (const auto& entry:rows) raw.push_back(entry.second);
            index=SurfaceIndex(std::move(raw),index.revision());
        }
        CHECK(index.size()==rows.size() && index.revision()==t+1);
        const auto center=point();
        const auto mask=static_cast<U>(rng()%8);
        const auto k=rng()%31;
        const std::array<SurfacePlane,2> planes{{{point(),value()},{point(),value()}}};
        std::vector<Id> range,inside;
        std::vector<std::pair<double,Id>> all;
        for (const auto& [id,a]:rows) {
            if (!(a.category&mask)) continue;
            const auto p=unit(a.direction);
            const auto q=p-unit(center);
            all.emplace_back(dot(q,q),id);
            if (angle(center,p)<=.35) range.push_back(id);
            if (dot(p,unit(planes[0].normal))>=planes[0].minimum &&
                dot(p,unit(planes[1].normal))>=planes[1].minimum) inside.push_back(id);
        }
        std::sort(all.begin(),all.end());
        std::vector<Id> out;
        std::vector<NearestAnchor> hits;
        CHECK(index.region(planes,mask,out).matched==inside.size() && out==inside);
        CHECK(index.nearby(center,.35*radius,radius,mask,out).matched==range.size() && out==range);
        CHECK(index.nearest(center,k,radius,mask,hits).matched==std::min<std::size_t>(k,all.size()));
        for (std::size_t i=0;i<hits.size();++i) {
            CHECK(hits[i].id==all[i].second);
            CHECK(std::abs(hits[i].arc_m-angle(center,rows.at(hits[i].id).direction)*radius)<1e-6);
        }
    }
}
}
int main() {
    axes();
    random_queries();
}
