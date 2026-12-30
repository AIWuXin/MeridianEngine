#include "check.hpp"
#include <meridian/surface_layer.hpp>

#include <algorithm>
#include <array>
#include <random>
#include <numbers>
#include <cmath>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace meridian::planet;
using U64=std::uint64_t;
using U32=std::uint32_t;

namespace {
void caps() {
    std::vector<Cell> cells;
    constexpr auto pi=std::numbers::pi;
    CHECK(cover_cap({1,0,0},pi,28,6,cells) && cells.size()==6);
    CHECK(!cover_cap({1,0,0},pi,28,5,cells) && cells.empty());
    CHECK(!cover_cap({0,1,0},.8,28,4,cells) && cells.empty());
    THROWS_AS(std::invalid_argument,cover_cap({0,1,0},pi,29,10,cells));
    THROWS_AS(std::invalid_argument,cover_cap({0,1,0},0,8,10,cells));
    THROWS_AS(std::invalid_argument,cover_cap({0,1,0},4,8,10,cells));
    THROWS_AS(std::invalid_argument,cover_cap({},.5,8,10,cells));
    constexpr U32 depth=5,side=1u<<depth;
    for (auto dir:{Vec{0,1,0},Vec{-1,1,0},Vec{1,1,1},Vec{.71,-.28,-.85}})
        for (double angle:{.004,.08,.5,1.55,1.93,3.095}) {
            CHECK(cover_cap(dir,angle,depth,6100,cells));
            std::vector<LayerWrite> writes;
            U64 encoded=0;
            for (auto c:cells) {
                CHECK(c.level<=depth);
                encoded+=U64{1}<<(2*(depth-c.level));
                writes.push_back({c,1});
            }
            auto layer=SurfaceLayer{}.painted(writes);
            U64 truth=0;
            const auto center=unit(dir);
            for (U32 face=0;face<6;++face)
                for (U32 y=0;y<side;++y)
                    for (U32 x=0;x<side;++x) {
                        const Cell c{static_cast<Face>(face),depth,x,y};
                        const bool selected=dot(center,c.sample())>=std::cos(angle);
                        CHECK(layer.uniform(c)==static_cast<U32>(selected));
                        truth+=selected;
                    }
            CHECK(truth==encoded);
            if (!cells.empty()) {
                const auto n=static_cast<U32>(cells.size());
                CHECK(cover_cap(dir,angle,depth,n,cells) && cells.size()==n);
                CHECK(!cover_cap(dir,angle,depth,n-1,cells) && cells.empty());
            }
        }
    CHECK(cover_cap({1,1,1},1.e-7,28,8192,cells));
    bool x=false,y=false,z=false;
    for (auto c:cells) {x|=c.face==Face::px;y|=c.face==Face::py;z|=c.face==Face::pz;}
    CHECK(x && y && z);
}
void boundaries() {
    const SurfaceLayer empty;
    constexpr U64 face_size=U64{1}<<56;
    const Cell first{Face::px,28,0,0};
    const Cell last{Face::nz,28,(1u<<28)-1,(1u<<28)-1};
    std::vector<LayerWrite> faces;
    for (U32 i=0;i<6;++i) faces.push_back({{static_cast<Face>(i),0,0,0},9});
    const auto all=empty.painted(faces);
    CHECK(empty.pages()==0 && !empty.runs() && empty.uniform(first)==0u);
    CHECK(all.snapshot()==std::vector<LayerRun>{{0,6*face_size,9}});
    CHECK(all.sample(first)==LayerSample{1,1,9,true});
    CHECK(all.at(last.sample())==9);
    CHECK(all.sample({Face::pz,0,0,0})==LayerSample{face_size,face_size,9,true});
    const auto holes=all.painted(std::array{LayerWrite{first,0},LayerWrite{last,0}});
    CHECK(holes.snapshot()==std::vector<LayerRun>{{1,6*face_size-1,9}});
    const auto change=holes.changes_from(all);
    CHECK(change.ranges()==2 && change.intersects(first) && change.intersects(last));
    CHECK(!change.intersects(first.adjacent(Side::north)));
    CHECK(!change.intersects(last.adjacent(Side::south)));
    CHECK(!holes.uniform(first.parent()) && holes.uniform(first)==0u);
    CHECK(holes.sample(first.parent())==LayerSample{3,4,9,false});
    CHECK(holes.sample(last.parent())==LayerSample{3,4,0,false});
    auto crossing=first.adjacent(Side::west);
    CHECK(crossing.face!=first.face);
    auto bridge=holes.painted(std::array{LayerWrite{first,7},LayerWrite{crossing,7}});
    CHECK(bridge.at(first.sample())==7 && bridge.at(crossing.sample())==7);
    CHECK(holes.at(first.sample())==0 && holes.at(crossing.sample())==9);
    CHECK(bridge.changes_from(holes).intersects(crossing));
    CHECK(!all.changes_from(all).ranges() && !all.changes_from(holes.painted(faces)).ranges());
    for (auto& f:faces) f.value=0;
    CHECK(!all.painted(faces).runs());
}
void invalid() {
    using Runs=std::vector<LayerRun>;
    for (const auto& rows:std::array<Runs,7>{
            Runs{{3,3,1}},Runs{{0,1,0}},Runs{{0,SurfaceLayer::end_key+1,1}},
            Runs{{2,1,2}},Runs{{1,3,2},{2,4,3}},Runs{{1,2,1},{2,4,1}},Runs{{8,9,2},{1,2,1}}}) {
        THROWS_AS(std::invalid_argument,SurfaceLayer::from_runs(rows));
    }
    CHECK(SurfaceLayer::from_runs({}).runs()==0);
    SurfaceLayer source;
    Cell invalid_cell{Face::px,5,32,0};
    THROWS_AS(std::invalid_argument,source.sample(invalid_cell));
    THROWS_AS(std::invalid_argument,source.uniform(invalid_cell));
    THROWS_AS(std::invalid_argument,source.painted(std::array{LayerWrite{{},7},LayerWrite{invalid_cell,4}}));
    std::array<LayerSample,4> out{};
    THROWS_AS(std::invalid_argument,source.raster(invalid_cell,1,out));
    THROWS_AS(std::invalid_argument,source.raster({Face::py,28,0,0},1,out));
    THROWS_AS(std::invalid_argument,source.raster({},255,out));
    THROWS_AS(std::invalid_argument,source.raster({},2,out));
    CHECK(source.runs()==0);
}
void order() {
    const Cell root{Face::nz,0,0,0},small{Face::nz,20,0,0},leaf{Face::nz,28,1,1};
    const std::array edits{LayerWrite{small,2},LayerWrite{leaf,8},LayerWrite{root,7},
        LayerWrite{leaf,0},LayerWrite{leaf,9}};
    const auto tree=SurfaceLayer{}.painted(edits);
    CHECK(tree.uniform(leaf)==9u && !tree.uniform(small));
    CHECK(tree.uniform(leaf.adjacent(Side::west))==7u);
    CHECK(tree.sample(small).marked==65536);
    const auto restored=SurfaceLayer::from_runs(tree.snapshot());
    CHECK(!restored.changes_from(tree).ranges() && tree.runs()==3);
    CHECK(tree.painted(std::array{LayerWrite{leaf,7}}).runs()==1);
}
void dense_reference() {
    // A full six-face array, row-major and updated in command order.
    constexpr U32 depth=5,side=1u<<depth,area=side*side;
    constexpr U64 factor=U64{1}<<(2*(28-depth));
    std::vector<U32> table(6*area);
    std::mt19937 gen(842254);
    auto random=[&](U32 n){return static_cast<U32>(gen()%n);};
    SurfaceLayer layer;
    for (unsigned round=0;round<48;++round) {
        auto before=table;
        std::vector<LayerWrite> batch;
        auto divided=layer;
        for (U32 k=0;k<80;++k) {
            const auto face=random(6);
            const auto level=static_cast<std::uint8_t>(random(depth+1));
            const auto count=1u<<level;
            const Cell cell{static_cast<Face>(face),level,random(count),random(count)};
            const auto value=random(6);
            batch.push_back({cell,value});
            const auto width=side/count;
            for (U32 y=0;y<width;++y) for (U32 x=0;x<width;++x)
                table[face*area+(cell.y*width+y)*side+(cell.x*width+x)]=value;
            if (k%10==9) divided=divided.painted(std::span{batch}.last<10>());
        }
        auto next=layer.painted(batch);
        auto diff=next.changes_from(layer);
        auto inverse=layer.changes_from(next);
        CHECK(next.snapshot()==divided.snapshot() && !next.changes_from(divided).ranges());
        auto restored=SurfaceLayer::from_runs(next.snapshot());
        CHECK(next.runs()==restored.runs() && next.snapshot()==restored.snapshot());
        CHECK(restored.changes_from(layer).ranges()==diff.ranges());
        for (U32 f=0;f<6;++f) {
            const auto face=static_cast<Face>(f);
            for (U32 level=0;level<=depth;++level) {
                const auto n=1u<<level;
                const auto w=side/n;
                std::vector<LayerSample> samples(n*n);
                restored.raster({face,0,0,0},static_cast<std::uint8_t>(level),samples);
                for (U32 y=0;y<n;++y) for (U32 x=0;x<n;++x) {
                    const Cell c{face,static_cast<std::uint8_t>(level),x,y};
                    const auto base=f*area+(y*side+x)*w;
                    const auto center=table[base+(w/2)*(side+1)];
                    bool uniform=true,changed=false;
                    U64 marked=0;
                    for (U32 j=0;j<w;++j) for (U32 i=0;i<w;++i) {
                        const auto p=base+j*side+i;
                        uniform&=table[p]==center;
                        changed|=table[p]!=before[p];
                        marked+=table[p]!=0;
                    }
                    const LayerSample expected{marked*factor,w*w*factor,center,uniform};
                    CHECK(next.sample(c)==expected && samples[y*n+x]==expected);
                    if (uniform) CHECK(next.uniform(c)==center && next.at(c.sample())==center);
                    else CHECK(!next.uniform(c));
                    CHECK(diff.intersects(c)==changed && inverse.intersects(c)==changed);
                }
            }
        }
        layer=std::move(next);
    }
}
void reuse() {
    std::vector<LayerRun> bands;
    for (U32 i=0;i<40'000;++i) bands.push_back({i*4u,i*4u+2,7});
    const auto basis=SurfaceLayer::from_runs(bands);
    CHECK(basis.pages()>100 && basis.shared_pages(basis)==basis.pages());
    auto a=basis;
    std::jthread reader([frozen=a,&bands] {
        for (int i=0;i<5;++i) CHECK(frozen.snapshot()==bands);
    });
    std::mt19937 gen(9311);
    std::vector<LayerWrite> edits;
    for (int i=0;i<200;++i) {
        const Cell c{Face::px,28,static_cast<U32>(gen()%256),static_cast<U32>(gen()%256)};
        edits.push_back({c,static_cast<U32>(gen()%9)});
        auto b=a.painted(std::span{edits}.last<1>());
        CHECK(a.shared_pages(b)+3>=a.pages());
        if (a.sample(c)!=b.sample(c)) CHECK(b.changes_from(a).ranges()==1);
        else CHECK(!b.changes_from(a).ranges());
        a=std::move(b);
    }
    auto bulk=basis.painted(edits);
    CHECK(a.snapshot()==bulk.snapshot() && basis.snapshot()==bands);
    CHECK(a.pages()<2*basis.pages()+1);
    CHECK(a.runs() && a.bytes()>=a.runs()*sizeof(LayerRun));
    const auto all=a.painted(std::array{LayerWrite{{Face::px,0,0,0},UINT32_MAX}});
    CHECK(all.runs()==1 && all.sample({Face::px,0,0,0}).uniform);
}
} // namespace
int main() {
    caps();
    boundaries();
    invalid();
    order();
    dense_reference();
    reuse();
}
