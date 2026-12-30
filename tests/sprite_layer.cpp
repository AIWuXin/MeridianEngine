#include "check.hpp"
#include <meridian/d3d11.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <stdexcept>

using namespace meridian;
using namespace meridian::d3d11;
using namespace meridian::pixels;
using U32=std::uint32_t;
using Mesh=std::vector<LayerVertex>;
using Image=std::vector<U32>;
using BatchData=std::vector<Instance>;
namespace {
constexpr U32 red=rgba(0xff0000),blue=rgba(0x0000ff),bg=rgba(0x00ff00);
Mesh quad(float w,float h,float left=1.f,float right=1.f) {
    return {{0,0,0,0,left},{w,0,1,0,right},{0,h,0,1,left},
            {0,h,0,1,left},{w,0,1,0,right},{w,h,1,1,right}};
}
bool close(U32 a,U32 b,int tolerance=1) {
    for (unsigned i=0;i<32;i+=8)
        if (std::abs(int(a>>i&255)-int(b>>i&255))>tolerance) return false;
    return true;
}
void same(const Image& a,const Image& b,int tolerance=1) {
    CHECK(a.size()==b.size());
    for (std::size_t i=0;i<a.size();++i) {
        if (!close(a[i],b[i],tolerance))
            std::fprintf(stderr,"index %zu: %08x vs %08x\n",i,a[i],b[i]);
        CHECK(close(a[i],b[i],tolerance));
    }
}
void timing(Renderer& r) {
    CHECK(!r.poll_timing() && !r.mark_timing() && !r.end_timing());
    if (!r.begin_timing(0)) {
        std::printf("timing=unsupported\n");
        return;
    }
    U32 valid=0;
    constexpr auto n=Renderer::timing_slots;
    for (U32 id=0;id<n;++id) {
        if (id) CHECK(r.begin_timing(id));
        CHECK(!r.begin_timing(100));
        for (U32 k=1;k<GpuTiming::max_intervals;++k) {
            r.begin(k%2?red:blue);
            CHECK(r.mark_timing());
        }
        CHECK(!r.mark_timing());
        r.begin(bg);
        CHECK(r.end_timing() && !r.end_timing());
    }
    CHECK(!r.begin_timing(n)); // Backpressure, even if the GPU has finished.
    r.wait();
    for (U32 id=0;id<n;++id) {
        const auto sample=r.poll_timing();
        CHECK(sample && sample->tag==id && sample->count==GpuTiming::max_intervals);
        if (sample->valid) {
            for (auto t:sample->milliseconds) CHECK(t>=0 && std::isfinite(t));
            ++valid;
        }
        // Reuse a retired slot while earlier samples still await collection.
        CHECK(r.begin_timing(n+id));
        r.begin(blue);
        CHECK(r.end_timing());
    }
    r.wait();
    for (U32 id=0;id<n;++id) {
        const auto sample=r.poll_timing();
        CHECK(sample && sample->tag==n+id && sample->count==1);
        valid+=sample->valid;
    }
    CHECK(!r.poll_timing());
    for (auto pixel:r.readback()) CHECK(pixel==blue);
    std::printf("timing_samples=%u valid=%u\n",2*n,valid);
}
void basic(Renderer& r) {
    const std::array<Palette,1> inks{Palette{red,blue,rgba(0xffffff,128)}};
    r.palettes(inks);
    r.atlas(2,2,std::array<std::uint8_t,4>{0,1,clear,2});
    const auto mesh=quad(64,32);
    auto front=BatchData{{0,0,64,32,{0,0,1,1},0,1}};
    auto other=BatchData{{0,0,64,32,{1,0,1,1},0,1}};
    auto invalid=front; invalid[0].palette=3;
    SpriteLayer absent;
    CHECK(absent.bytes()==0 && absent.size().width==0);
    r.begin(bg);
    THROWS_AS(std::invalid_argument,r.bake({0,1},front));
    THROWS_AS(std::invalid_argument,r.bake({2,1},invalid));
    THROWS_AS(std::invalid_argument,r.composite(absent,mesh));
    auto src=r.bake({64,32},front);
    CHECK(src.bytes()==4*(64*32+32*16+16*8+8*4+4*2+2+1));
    auto layer=std::move(src);
    CHECK(src.bytes()==0 && layer.size().width==64 && layer.size().height==32);
    CHECK(r.stats().cached_pixels==2048);
    r.composite(layer,mesh);
    same(r.readback(),Image(2048,red),0);
    CHECK(r.stats().composites==1);
    r.begin(bg);
    r.composite(layer,mesh,1,.5f,other);
    same(r.readback(),Image(2048,rgba(0x800080)));
    r.begin(bg);
    r.composite(layer,mesh,.5f,1,other);
    same(r.readback(),Image(2048,rgba(0x008080)));
    r.begin(bg);
    r.composite(layer,mesh,1,.5f,{});
    same(r.readback(),Image(2048,rgba(0x808000)));
    r.begin(bg);
    r.composite(layer,quad(64,32,-1,1));
    auto result=r.readback();
    for (U32 i=0;i<result.size();++i) CHECK(result[i]==(i%64<32?bg:red));
    r.begin(bg);
    r.redraw(layer,{11,7,17,19},other);
    r.redraw(layer,{60,27,4,5},{});
    CHECK(r.stats().cached_pixels==17*19+20);
    THROWS_AS(std::invalid_argument,r.redraw(layer,{63,0,2,32},{}));
    THROWS_AS(std::invalid_argument,r.redraw(layer,{63,0,1,32},invalid));
    THROWS_AS(std::invalid_argument,r.composite(layer,mesh,1,.9f,invalid));
    THROWS_AS(std::invalid_argument,r.composite(layer,mesh,1,-.5f));
    THROWS_AS(std::invalid_argument,r.composite(layer,mesh,1.1f));
    auto bad=mesh;
    bad[1].x=std::numeric_limits<float>::quiet_NaN();
    THROWS_AS(std::invalid_argument,r.composite(layer,bad));
    THROWS_AS(std::invalid_argument,r.composite(layer,std::span{mesh}.first(4)));
    r.composite(layer,mesh);
    result=r.readback();
    for (U32 y=0;y<32;++y) for (U32 x=0;x<64;++x) {
        auto expected=x>=11 && x<28 && y>=7 && y<26?blue:x>=60 && y>=27?bg:red;
        CHECK(result[y*64+x]==expected);
    }

    // Cached output must survive a source atlas/palette swap and resize.
    r.palettes(std::array<Palette,1>{Palette{blue,red}});
    r.begin(bg);
    r.composite(layer,mesh);
    same(r.readback(),result,0);
    r.palettes(inks);
    r.redraw(layer,{0,0,64,32},front);
    r.redraw(layer,{32,0,32,32},other);
    r.resize({1,1});
    r.begin(bg);
    r.composite(layer,quad(1,1));
    same(r.readback(),Image(1,rgba(0x800080)));
    r.begin(bg);
    r.composite(layer,quad(1,1),1,1,front);
    same(r.readback(),Image(1,red),0);
    // Alternate depth, live, baked and interface input paths.
    r.resize({64,32});
    r.begin(bg);
    r.canvas(1,1,std::array{red});
    r.composite(layer,mesh,1,1,other);
    r.overlay(front);
    same(r.readback(),Image(2048,red),0);
    r.sprites(other);
    same(r.readback(),Image(2048,blue),0);
}
void retained(Renderer& r,Renderer& peer) {
    constexpr planet::Viewport size{95,77};
    r.resize(size);
    peer.resize(size);
    const auto mesh=quad(95,77,-.125f,1.f);
    const std::array<Palette,1> inks{Palette{red,blue,rgba(0xffffff,128)}};
    r.palettes(inks);
    r.atlas(2,2,std::array<std::uint8_t,4>{0,1,clear,2});
    const BatchData base{{0,0,95,77,{0,0,1,1},0,.8f}};
    const BatchData street{{-11,1,85.25f,90,{1,0,1,1},0,.6f},
                            {15.25f,0,66,73,{0,0,2,2},0,1},
                            {44.375f,1,44,66,{1,1,1,1},0,.7f}};
    r.begin(bg);
    const auto layer=r.bake(size,base);
    ScreenDetail empty;
    CHECK(!empty.bytes());
    THROWS_AS(std::invalid_argument,r.composite_resolved(layer,mesh,1,1,empty));
    r.resolve_detail(empty,street);
    auto screen=std::move(empty);
    CHECK(!empty.bytes() && screen.bytes()==95*77*4);
    for (float a:{.05f,.25f,.5f,.99f,1.f}) for (float k:{0.f,.01f,.3f,.875f,1.f}) {
        r.begin(bg);
        r.composite(layer,mesh,a,k,street);
        const auto expected=r.readback();
        // The transient surface is deliberately overwritten between uses.
        r.begin(blue);
        r.composite(layer,mesh,1,1,base);
        r.begin(bg);
        r.composite_resolved(layer,mesh,a,k,screen);
        CHECK(r.stats().instances==0 && r.stats().draw_calls==1);
        same(r.readback(),expected,0);
    }
    peer.begin(red);
    const auto other=peer.bake(size,{});
    THROWS_AS(std::invalid_argument,peer.composite_resolved(other,mesh,1,1,screen));
    THROWS_AS(std::invalid_argument,r.composite_resolved(layer,mesh,1,-1,screen));
    auto bad=street;
    bad[1].palette=4;
    THROWS_AS(std::invalid_argument,r.resolve_detail(screen,bad));
    CHECK(!screen.bytes());
    THROWS_AS(std::invalid_argument,r.composite_resolved(layer,mesh,1,1,screen));
    r.begin(bg);
    r.resolve_detail(screen,street);
    r.resize({31,13});
    r.begin(blue);
    THROWS_AS(std::invalid_argument,r.composite_resolved(layer,mesh,1,1,screen));
    r.resolve_detail(screen,{});
    CHECK(screen.bytes()==31*13*4);
    r.composite_resolved(layer,quad(31,13),1,1,screen);
    same(r.readback(),Image(31*13,blue),0);
    r.resolve_detail(screen,base);
    r.composite_resolved(layer,quad(31,13),1,1,screen);
    same(r.readback(),Image(31*13,rgba(0xcc0033)),1);
}
void incremental(Renderer& r) {
    constexpr planet::Viewport size{139,87};
    r.resize(size);
    auto mesh=quad(139,87);
    BatchData items;
    std::mt19937 rng(913);
    r.begin(bg);
    auto layer=r.bake(size,{});
    for (unsigned i=0;i<100;++i) {
        U32 x=static_cast<U32>(rng()%size.width),y=static_cast<U32>(rng()%size.height);
        U32 w=std::min(1+static_cast<U32>(rng()%30),size.width-x);
        U32 h=std::min(1+static_cast<U32>(rng()%22),size.height-y);
        items.push_back({float(x),float(y),float(w),float(h),{0,0,2,2},0,i%3?.8f:1.f});
        r.redraw(layer,{x,y,w,h},items);
    }
    r.begin(bg);
    r.composite(layer,mesh);
    const auto got=r.readback();
    auto full=r.bake(size,items);
    r.begin(bg);
    r.composite(full,mesh);
    same(got,r.readback());
    r.begin(bg);
    r.composite(full,mesh,1,1,items);
    same(got,r.readback());
    r.resize({23,17});
    mesh=quad(23,17);
    r.begin(bg); r.composite(layer,mesh);
    auto small=r.readback();
    r.begin(bg); r.composite(full,mesh);
    same(small,r.readback());
}
// Straddle half-pixel boundaries in a distant patch. Both direct draws
// and scrolled layer updates must have the same coverage as CPU picking.
void fractional(Renderer& r) {
    constexpr planet::Viewport size{5120,123};
    constexpr Rect area{4397,11,674,101};
    r.resize(size);
    BatchData items;
    Image expected(size.width*size.height,bg);
    for (U32 i=0;i<91;++i) {
        auto x=float(area.x+2+7*i)+.5f+(static_cast<int>(i%9)-4)/2048.f;
        auto y=18.5f+(static_cast<int>(i%13)-6)/8192.f;
        auto w=3.f+(static_cast<int>(i%5)-2)/2048.f;
        auto h=76.f+(static_cast<int>(i%7)-3)/8192.f;
        items.push_back({x,y,w,h,{0,0,1,1},0,1});
        for (U32 j=area.y;j<area.y+area.height;++j) for (U32 k=0;k<7;++k) {
            const auto u=area.x+7*i+k;
            if (u+.5f>=x && u+.5f<x+w && j+.5f>=y && j+.5f<y+h)
                expected[j*size.width+u]=red;
        }
    }
    r.begin(bg);
    r.sprites(items);
    same(expected,r.readback(),0);
    auto full=r.bake(size,items);
    auto patched=r.bake(size,{});
    r.redraw(patched,area,items);
    auto mesh=quad(float(size.width),float(size.height));
    r.begin(bg);
    r.composite(full,mesh);
    auto a=r.readback();
    r.begin(bg);
    r.composite(patched,mesh);
    same(a,r.readback(),0);
    same(a,expected);
}
void cutaway(Renderer& r) {
    constexpr U32 w=92,h=70;
    r.resize({w,h});
    const std::array<Palette,1> ink{Palette{red,blue}};
    const std::array<std::uint8_t,2> colors{0,1};
    r.palettes(ink);
    r.atlas(2,1,colors);
    const AtlasView atlas{2,1,colors,ink};
    Batch b;
    b.begin(w,h);
    CHECK(b.add({{{1,0,1,1},0,0},{3,9,8},0,0,w,h,0,1,true,2}));
    CHECK(b.add({{{0,0,1,1},0,0},{3,8,9},0,0,w,h,0,1,true,1}));
    Cutaway mask{{3,8,9},45,34,10,25};
    for (auto block:{1.f,2.f,3.f,4.f}) for (float minimum:{0.f,.04f,.2f}) {
        mask.cell=block;
        mask.minimum=minimum;
        const auto pass=b.finish(mask);
        r.begin(bg);
        r.cutaway(pass);
        CHECK(r.stats().draw_calls==2 && r.stats().instances==2);
        auto image=r.readback();
        for (U32 y=0;y<h;++y) for (U32 x=0;x<w;++x) {
            const float alpha=mask.opacity(x+.5f,y+.5f);
            const auto blend=static_cast<U32>(std::lround(255.f*alpha));
            const auto expected=(255-blend)|(blend<<16)|0xff000000u;
            CHECK(close(image[y*w+x],expected));
            auto hit=b.pick(x,y,atlas,.15f);
            CHECK(hit && hit->token==(alpha>=.15f?2u:1u));
        }
    }
    CutawayPass invalid=b.finish(mask);
    invalid.first=3;
    THROWS_AS(std::invalid_argument,r.cutaway(invalid));
    invalid.first=0;
    invalid.mask.outer=0;
    THROWS_AS(std::invalid_argument,r.cutaway(invalid));
    mask.after={4,0,0};
    r.begin(bg);
    r.cutaway(b.finish(mask));
    CHECK(r.stats().draw_calls==1);
    same(r.readback(),Image(w*h,blue),0);
    mask.after={0,0,0};
    mask.minimum=0;
    r.begin(bg);
    r.cutaway(b.finish(mask));
    CHECK(r.stats().draw_calls==1 && r.readback()[34*w+45]==bg);
    r.sprites(b.finish());
    same(r.readback(),Image(w*h,blue),0);
}
void sphere() {
    planet::Camera c(6371000,{640,480});
    planet::Frame f;
    const planet::GridProjection projection(c,f);
    Mesh mesh;
    LayerMapping mapping{{-80,30},{180,-120},{70,120}};
    THROWS_AS(std::invalid_argument,project_layer(projection,mapping,0,1,mesh));
    THROWS_AS(std::invalid_argument,project_layer(projection,mapping,UINT32_MAX,2,mesh));
    project_layer(projection,mapping,8,12,mesh);
    CHECK(mesh.size()==8*12*6);
    for (auto v:mesh) {
        auto p=mapping.origin+mapping.u*v.u+mapping.v*v.v;
        auto spot=c.project(f.surface(planet::IsoGrid{}.offset(p),c.radius()));
        CHECK(std::hypot(spot.pixel.x-v.x,spot.pixel.y-v.y)<.002);
    }
}
} // namespace
int main(int argc,char**) {
    const auto mode=argc>1?Device::hardware:Device::software;
    Renderer renderer({{64,32},6,nullptr,mode});
    std::printf("adapter=%s\n",renderer.adapter().c_str());
    timing(renderer);
    basic(renderer);
    incremental(renderer);
    fractional(renderer);
    cutaway(renderer);
    sphere();
    Renderer second({{2,2},6,nullptr,mode});
    auto src=second.bake({2,2},{});
    THROWS_AS(std::invalid_argument,renderer.composite(src,quad(2,2)));
    THROWS_AS(std::invalid_argument,renderer.redraw(src,{0,0,2,2},{}));
    retained(renderer,second);
    std::printf("patches=100 odd_size=139x87 clipped=1 mip=1 live=1 reused=25 result=PASS\n");
}
