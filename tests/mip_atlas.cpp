#include "check.hpp"
#include <meridian/mip_atlas.hpp>
#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>

using namespace meridian::pixels;
using U32=std::uint32_t;

static void continuous() {
    std::array<Palette,1> palette{};
    palette[0][1]=rgba(0xabcdef);
    const std::array<std::uint8_t,4> texels{1,clear,1,clear};
    const Rect original{0,0,2,2};
    MipAtlas mips({2,2,texels,palette},std::array{original});
    const auto atlas=mips.view(palette);
    const Sprite edge{{original,0,0},{0,0,1},0,0,.4f,.4f,0,1,true,17};
    Batch b;
    b.begin(2,2);
    CHECK(b.add(edge,mips,MipFilter::blend));
    const auto quad=b.finish().front();
    CHECK(quad.texels.width==2 && quad.mip.x==0 && quad.mip.y==2);
    CHECK(std::abs(quad.mip.weight-.5f)<.00001f);
    // At the only covered pixel the source contributes half coverage
    // and the reduced texel is solid. Weight both before thresholding.
    CHECK(b.pick(0,0,atlas,.749f)->token==17);
    CHECK(!b.pick(0,0,atlas,.751f));
    palette[0][1]=rgba(0xabcdef,128);
    CHECK(std::abs(b.pick(0,0,atlas)->alpha-.75f*128.f/255.f)<.00001f);
    CHECK(!b.pick(0,0,atlas,.4f));
    AtlasView short_atlas{2,2,texels,palette};
    THROWS_AS(std::invalid_argument,b.pick(0,0,short_atlas));
    for (float scale:{.45f,1.f,2.f}) {
        const auto p=mips.sample(original,2*scale,2*scale);
        CHECK(p.texels.width==2 && !p.mip.weight);
    }
    CHECK(mips.sample(original,.7f,.7f).texels.width==1);
    CHECK(mips.sample(original,.7f,4.f).texels.width==2);
    CHECK(mips.sample({0,0,2,1},.2f,.1f).texels.width==2);
}
// Enough overlapping source rectangles to exercise the accelerated index
// and its collision fallback. A missing rectangle can share an origin.
static void catalog() {
    std::array<Palette,1> p{};
    std::vector<std::uint8_t> ink(256*32,6);
    std::vector<Rect> all;
    for (U32 y=0;y<29;++y) for (U32 x=0;x<253;++x)
        all.push_back({x,y,3+(x&1),3+(y&1)});
    MipAtlas a({256,32,ink,p},all);
    CHECK(a.registered()==all.size());
    for (auto s:all) {
        auto r=a.sample(s,.01f,.01f).texels;
        auto t=a.select(s,.01f,.01f);
        CHECK(r.width==1 && r.height==1 && r.y>=32);
        CHECK(t.x==r.x && t.y==r.y);
        s.width=2;
        CHECK(a.sample(s,.01f,.01f).texels.y==s.y && a.select(s,.01f,.01f).width==2);
    }
}
int main() {
    continuous();
    catalog();
    std::array<Palette,2> palette{};
    for (U32 i=0;i<16;++i) palette[0][i]=rgba(i*0x100c0bu);
    palette[1]=palette[0];
    palette[1][2]=rgba(0x4070f0,32);
    std::vector<std::uint8_t> texels(32*15,14);
    std::mt19937 rng(93);
    for (U32 y=0;y<15;++y) for (U32 x=0;x<17;++x)
        texels[y*32+x]=(rng()&7)<4?clear:1;
    for (U32 y=0;y<8;++y) for (U32 x=0;x<8;++x)
        texels[y*32+x+17]=x<4?2:clear;
    AtlasView src{32,15,texels,palette};
    Rect odd{0,0,17,15},square{17,0,8,8};
    std::array<Rect,3> regions{square,odd,square};
    MipAtlas mips(src,regions);
    auto atlas=mips.view(palette);
    CHECK(mips.registered()==2 && atlas.height>15 && atlas.width==32);
    std::reverse(regions.begin()+1,regions.end());
    MipAtlas copy(src,regions);
    CHECK(std::ranges::equal(copy.view(palette).indices,atlas.indices));
    CHECK(std::equal(texels.begin(),texels.end(),atlas.indices.begin()));
    CHECK(mips.select(odd,34,30).y==0);
    CHECK(mips.select(odd,4,15).y==0);
    CHECK(mips.select({0,0,12,12},2,2).y==0);
    CHECK(mips.select(square,2,2).width==4);
    CHECK(mips.select(square,1,1).width==2);
    CHECK(mips.select(square,.1f,.1f).width==1);
    // Independent reference: repeat the original into a common subpixel grid,
    // count all opaque samples in each footprint and check edge coverage.
    U32 levels=0,previous=17;
    for (float m:{6.f,3.f,1.5f,.9f,.4f}) {
        auto r=mips.select(odd,m,m==.9f?.7f:m);
        CHECK(r.width<previous && r.y>=15 && r.y+r.height<=atlas.height);
        ++levels;
        previous=r.width;
        for (U32 y=0;y<r.height;++y) for (U32 x=0;x<r.width;++x) {
            unsigned n=0;
            for (U32 v=0;v<15;++v) for (U32 u=0;u<17;++u) {
                auto offset=((y*15+v)/r.height)*32+(x*17+u)/r.width;
                n+=texels[offset]==1;
            }
            auto color=atlas.indices[(r.y+y)*32+r.x+x];
            CHECK(color==(n*2>=17*15?1:clear));
        }
    }
    CHECK(levels==5);
    // Every midpoint has a unique pair, even for odd dimensions.
    auto current=odd;
    float scale=.4f;
    for (unsigned level=0;level<5;++level,scale*=.5f) {
        const auto pair=mips.sample(odd,17*scale,15*scale);
        CHECK(pair.texels.x==current.x && pair.texels.y==current.y);
        CHECK(std::abs(pair.mip.weight-.5f)<.00001f);
        const auto lower=mips.sample(odd,17*scale*.8f,15*scale*.8f);
        CHECK(lower.texels.width==(current.width+1)/2 && lower.texels.height==(current.height+1)/2);
        CHECK(pair.mip.x==lower.texels.x && pair.mip.y==lower.texels.y && !lower.mip.weight);
        current=lower.texels;
    }
    CHECK(current.width==1 && current.height==1);
    Batch batch;
    Sprite house{{square,4,8},{0,0,3},8,8,.25f,.25f,0,1,true,123};
    batch.begin(16,12);
    CHECK(batch.add(house,mips));
    auto a=batch.finish().front();
    CHECK(a.texels.width==4 && a.x==7 && a.y==6 && a.width==2 && a.height==2);
    CHECK(batch.pick(7,6,atlas)->token==123 && !batch.pick(8,6,atlas));
    batch.begin(16,12);
    house.palette=1;
    CHECK(batch.add(house,mips));
    CHECK(!batch.pick(7,6,atlas) && batch.pick(7,6,atlas,.1f));
    THROWS_AS(std::length_error,MipAtlas(src,regions,0,15));
    THROWS_AS(std::invalid_argument,MipAtlas(src,regions,2));
    THROWS_AS(std::invalid_argument,MipAtlas(src,std::array{Rect{30,0,3,3}}));
    THROWS_AS(std::invalid_argument,MipAtlas(src,std::array{Rect{0,0,UINT32_MAX,1}}));
    THROWS_AS(std::invalid_argument,MipAtlas(src,std::array{Rect{0,0,2,0}}));
    texels[0]=30;
    THROWS_AS(std::invalid_argument,MipAtlas(src,regions));
}
