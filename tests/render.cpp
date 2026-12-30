#include "check.hpp"
#include <meridian/d3d11.hpp>
#include <meridian/mip_atlas.hpp>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <stdexcept>

using namespace meridian;
using namespace meridian::pixels;

int main(int argc, char**) try {
    THROWS_AS(std::invalid_argument, d3d11::Renderer({{16,12},8193}));
    d3d11::Renderer renderer({{16,12},8192,nullptr,
        argc > 1 ? d3d11::Device::hardware : d3d11::Device::software});
    std::printf("adapter=%s\n",renderer.adapter().c_str());
    std::array<Palette,2> palettes{};
    for (unsigned i = 0; i < 16; ++i) palettes[0][i] = rgba(0x102030u+i*0x070604u);
    palettes[1][0] = rgba(0x0011ff);
    renderer.palettes(palettes);
    std::array<std::uint8_t,4> texels{0,1,2,clear};
    renderer.atlas(2,2,texels);
    Batch batch;
    batch.begin(16,12);
    CHECK(batch.add({{{0,0,2,2},1,1},{0,0,1},8,6,2,2}));
    CHECK(batch.add({{{0,0,1,1},0,0},{1,0,2},7,5,1,1,1}));
    auto bg = rgba(0xdead00);
    renderer.begin(bg);
    renderer.sprites(batch.finish());
    renderer.wait();
    auto frame = renderer.readback();
    for (unsigned y = 0; y < 12; ++y) {
        for (unsigned x = 0; x < 16; ++x) {
            auto expected = bg;
            if (x >= 6 && x < 10 && y >= 4 && y < 8) {
                auto ink = texels[(x-6)/2 + (y-4)/2*2];
                if (ink != clear) expected = palettes[0][ink];
            }
            if (x == 7 && y == 5) expected = palettes[1][0];
            CHECK(frame[y*16+x] == expected);
        }
    }
    CHECK(renderer.stats().instances == 2 && renderer.stats().draw_calls == 1);
    // Force the front-to-back cutout path with thousands of identical
    // overlapping quads, then compare every pixel to painter order.
    std::vector<Instance> dense(5000,batch.finish().front());
    dense.push_back(batch.finish().back());
    renderer.begin(bg);
    renderer.sprites(dense);
    CHECK(renderer.readback() == frame);
    {
        // Independent overlay atlas. No palette remap and no mutation of
        // terrain/sprite resources, even across partial updates.
        std::array panel{Instance{2,1,6,4,{0,0,3,2},0,1}};
        THROWS_AS(std::invalid_argument,renderer.overlay(panel));
        const auto white=rgba(0xffffff),black=rgba(0x000000);
        const auto orange=rgba(0xff9900);
        std::array image{white,rgba(0x71007f,0),rgba(0x00ff00,128),orange,orange,white};
        THROWS_AS(std::invalid_argument,renderer.canvas(2,2,image));
        THROWS_AS(std::invalid_argument,renderer.update_canvas({0,0,3,2},image));
        renderer.begin(black);
        renderer.canvas(3,2,image);
        CHECK(renderer.stats().uploaded_bytes==24);
        renderer.overlay(panel);
        auto first=renderer.readback();
        CHECK(first[16+2]==white && first[16+4]==black && first[16+6]==rgba(0x008000));
        CHECK(first[16*3+4]==orange && first[16*4+7]==white && first[16*5+7]==black);
        const std::array patch{orange,white};
        THROWS_AS(std::invalid_argument,renderer.update_canvas({1,UINT32_MAX,1,2},patch));
        THROWS_AS(std::invalid_argument,renderer.update_canvas({1,0,UINT32_MAX,2},patch));
        THROWS_AS(std::invalid_argument,renderer.update_canvas({1,0,1,1},patch));
        renderer.begin(black);
        renderer.update_canvas({1,0,1,2},patch);
        CHECK(renderer.stats().uploaded_bytes==8);
        renderer.overlay(panel);
        const auto second=renderer.readback();
        for (unsigned y=0;y<12;++y) for (unsigned x=0;x<16;++x) {
            const auto before=first[y*16+x];
            const auto changed=x>=4 && x<6 && y>=1 && y<5;
            CHECK(second[y*16+x]==(changed?(y<3?orange:white):before));
        }
        renderer.canvas(3,2,image);
        renderer.begin(black);
        renderer.overlay(panel);
        CHECK(first==renderer.readback());
        panel[0].palette=1;
        THROWS_AS(std::invalid_argument,renderer.overlay(panel));
        panel[0]={-1,-1,2,2,{0,0,1,1},0,.5f};
        renderer.begin(black);
        renderer.canvas(1,1,std::span{image}.first<1>());
        renderer.overlay(panel);
        const auto top=renderer.readback();
        std::printf("half_white=%08x right=%08x below=%08x\n",top[0],top[1],top[16]);
        // 255 * 0.5 is exactly between two UNORM8 codes. WARP and the
        // hardware blend unit resolve this tie in opposite directions.
        CHECK((top[0]==rgba(0x808080) || top[0]==rgba(0x7f7f7f)) && top[1]==black && top[16]==black);
        renderer.begin(bg);
        renderer.sprites(dense);
        CHECK(renderer.readback()==frame);
        std::printf("overlay_alpha=1 canvas_partial=1 indexed_unchanged=1\n");
    }
    {
        const auto black=rgba(0);
        auto colors=palettes;
        colors[0][1]=rgba(0xffffff);
        colors[1][1]=rgba(0xffffff,128);
        const std::array<std::uint8_t,4> edge{1,clear,1,clear};
        const Rect r{0,0,2,2};
        MipAtlas mips({2,2,edge,colors},std::array{r});
        auto packed=mips.view(colors);
        renderer.atlas(packed.width,packed.height,packed.indices);
        renderer.palettes(colors);
        batch.begin(16,12);
        for (unsigned i=0;i<2;++i)
            CHECK(batch.add({{r,0,0},{0,0,i},static_cast<float>(i),0,.4f,.4f,i,1,true,i+1},
                mips,MipFilter::blend));
        renderer.begin(black);
        const auto draw=batch.finish();
        renderer.sprites(draw);
        auto coverage=renderer.readback();
        for (unsigned i=0;i<2;++i) {
            auto alpha=batch.pick(i,0,packed)->alpha;
            const auto expected=i?96.f:191.25f;
            CHECK(std::abs(alpha*255.f-expected)<.01f);
            for (auto shift:{0u,8u,16u}) {
                const auto value=(coverage[i]>>shift)&255;
                CHECK(std::abs(static_cast<float>(value)-expected)<=1.f);
            }
        }
        CHECK(coverage[2]==black);
        std::array bad{draw.front()};
        THROWS_AS(std::invalid_argument,renderer.overlay(bad));
        bad[0].mip.y=static_cast<std::uint16_t>(packed.height);
        THROWS_AS(std::invalid_argument,renderer.sprites(bad));
        bad[0].mip={0,2,-.1f};
        THROWS_AS(std::invalid_argument,renderer.sprites(bad));
        bad[0].mip.weight=1.1f;
        THROWS_AS(std::invalid_argument,renderer.sprites(bad));
        std::printf("mip_overlap=%08x recolored=%08x alpha_pick=1\n",coverage[0],coverage[1]);
        renderer.palettes(palettes);
    }
    std::array<std::uint8_t,16*16> miniature{};
    for (unsigned y=0;y<16;++y) for (unsigned x=0;x<16;++x)
        miniature[y*16+x]=(x<8)?static_cast<std::uint8_t>(y<8?1:7):clear;
    const Rect building{0,0,16,16};
    MipAtlas mips({16,16,miniature,palettes},std::array{building});
    const auto packed=mips.view(palettes);
    renderer.atlas(packed.width,packed.height,packed.indices);
    batch.begin(16,12);
    CHECK(batch.add({{building,8,16},{0,0,1},8,9,.25f,.25f,0,1,true,42},mips));
    renderer.begin(bg);
    renderer.sprites(batch.finish());
    auto tiny=renderer.readback();
    for (unsigned y=0;y<12;++y) for (unsigned x=0;x<16;++x) {
        bool visible=x>=6 && x<8 && y>=5 && y<9;
        CHECK(tiny[y*16+x]==(visible?palettes[0][y<7?1:7]:bg));
        CHECK(bool(batch.pick(x,y,packed))==visible);
    }
    THROWS_AS(std::invalid_argument, renderer.upload(0,texels));
    renderer.resize({256,144});
    planet::Camera camera(6'371'000,{256,144},{},planet::Frame{{1,1,1}});
    planet::TileBudget budget;
    budget.slots = 512;
    budget.blend_px=.2;
    budget.progressive=true;
    planet::Tiles tiles(budget);
    std::array<std::uint8_t,64*64> page;
    auto send = [&](std::uint32_t slot, planet::Cell c) {
        page.fill(static_cast<std::uint8_t>(c.face));
        renderer.upload(slot,page);
    };
    for (unsigned i = 0; i < 6; ++i) send(i,{static_cast<planet::Face>(i),0,0,0});
    // A half-weight transition must sample the correct quadrant at both
    // levels, even where the screen crosses a cube corner. Compare every
    // pixel to independent renders of the parent and child textures.
    {
        camera.set_zoom(16.7);
        std::vector<planet::TileRef> roots,children;
        for (unsigned i=0;i<6;++i) {
            planet::Cell parent{static_cast<planet::Face>(i),0,0,0};
            roots.push_back({parent,i,0.,false});
            for (unsigned p=0;p<page.size();++p)
                page[p]=static_cast<std::uint8_t>((p/64+5*(p%64)+i)%8);
            renderer.upload(i,page);
            for (auto c:parent.children()) {
                unsigned id=6+static_cast<unsigned>(children.size());
                page.fill(static_cast<std::uint8_t>(8+(id%8)));
                renderer.upload(id,page);
                children.push_back({c,id,0.,false,i,0.});
            }
        }
        auto image=[&](const auto& data) {
            renderer.begin(bg);
            renderer.surface(camera,data);
            return renderer.readback();
        };
        auto coarse=image(roots),fine=image(children);
        for (auto& child:children) child.parent_weight=1;
        CHECK(image(children)==coarse && fine!=coarse);
        for (auto& child:children) child.parent_weight=.5;
        auto mixed=image(children);
        for (std::size_t i=0;i<mixed.size();++i)
            for (auto shift:{0,8,16}) {
                auto byte=[&](std::uint32_t c){return (c>>shift)&255u;};
                const auto ideal=(127*byte(fine[i])+128*byte(coarse[i])+127)/255;
                CHECK(std::abs(static_cast<int>(ideal)-static_cast<int>(byte(mixed[i])))<=1);
            }
        auto stalled=children;
        for (std::size_t i=0;i<stalled.size();++i) {
            auto& child=stalled[i];
            child.parent_weight=0.;
            if (i%3) {
                child.inherited=true;
                child.slot=child.parent_slot;
                child.parent_slot=UINT32_MAX;
            }
        }
        auto partial=image(stalled);
        std::size_t sharper=0,borrowed=0;
        for (std::size_t i=0;i<partial.size();++i) {
            CHECK(partial[i]==coarse[i] || partial[i]==fine[i]);
            sharper+=partial[i]!=coarse[i];
            borrowed+=partial[i]!=fine[i];
        }
        CHECK(sharper && borrowed);
        for (std::size_t i=0;i<children.size();++i) {
            auto& child=stalled[i];
            child.inherited=true;
            child.slot=children[i].parent_slot;
            child.parent_slot=UINT32_MAX;
        }
        CHECK(image(stalled)==coarse);
        stalled[2].parent_weight=.5;
        THROWS_AS(std::invalid_argument,image(stalled));
        auto invalid=roots;
        invalid.front().inherited=true;
        THROWS_AS(std::invalid_argument,image(invalid));
        auto high=children;
        // Last six array slices. Distinct child rasters share each slice.
        for (unsigned i=0;i<high.size();++i) {
            auto& c=high[i];
            page.fill(static_cast<std::uint8_t>(8+c.slot%8));
            c.slot=8191-i;
            renderer.upload(c.slot,page);
        }
        for (unsigned i=0;i<6;++i) {
            for (unsigned p=0;p<page.size();++p)
                page[p]=static_cast<std::uint8_t>((p/64+5*(p%64)+i)%8);
            renderer.upload(7776+i,page);
        }
        for (auto& t:high) t.parent_slot+=7776;
        CHECK(image(high)==mixed);
        for (auto& t:high) t.parent_weight=0.;
        CHECK(image(high)==fine);
        THROWS_AS(std::invalid_argument,renderer.upload(8192,page));
        std::printf("quadrants ready=%zu inherited=%zu high_slot=8191\n",sharper,borrowed);
        children[0].parent_weight=1.1;
        THROWS_AS(std::invalid_argument,image(children));
        children[0].parent_weight=.5;
        children[0].parent_slot=511;
        THROWS_AS(std::invalid_argument,image(children));
        roots[0].parent_weight=.5;
        roots[0].parent_slot=3;
        THROWS_AS(std::invalid_argument,image(roots));
        for (unsigned i=0;i<6;++i) send(i,roots[i].cell);
    }
    std::uint64_t samples = 0, seams = 0;
    for (unsigned j = 0; j < 96; ++j) {
        camera.set_zoom(-1.7+19.4*(j<48 ? j : 95-j)/47);
        if (j > 32 && j < 64) camera.orbit({.7,-.4,.1},.18);
        renderer.begin(bg);
        for (auto r : tiles.plan(camera,20)) {
            auto slot = tiles.complete(r);
            CHECK(slot);
            send(*slot,r.cell);
        }
        renderer.surface(camera,tiles.visible());
        auto pixels = renderer.readback();
        for (unsigned y = 0; y < 144; ++y) {
            for (unsigned x = 0; x < 256; ++x) {
                const auto gpu = pixels[y*256+x];
                CHECK(gpu != rgba(0xff00ff));
                auto normal = camera.pick({x+.5,y+.5});
                if (!normal) continue;
                ++samples;
                auto face = static_cast<unsigned>(planet::Cell::locate(*normal,0).face);
                if (gpu != palettes[0][face]) {
                    std::array mag{std::abs(normal->x),std::abs(normal->y),std::abs(normal->z)};
                    std::sort(mag.begin(),mag.end());
                    CHECK(mag[2]-mag[1] < 2e-6);
                    ++seams;
                }
            }
        }
    }
    camera.set_zoom(17.7);
    camera.focus(planet::Frame{});
    static_cast<void>(tiles.plan(camera,0));
    renderer.begin(bg);
    renderer.surface(camera,tiles.visible());
    const auto bare=renderer.readback();
    d3d11::Lighting lit;
    lit.ring.normal={0,.9,.4};
    lit.ring.opacity=1;
    lit.ring.shadow=0;
    renderer.begin(bg);
    renderer.surface(camera,tiles.visible(),lit);
    const auto band=renderer.readback();
    const auto size=camera.radius()*camera.pixels_per_metre();
    unsigned front=0,back=0,sky=0;
    for (unsigned i=0;i<band.size();++i) {
        const auto x=(i%256+.5-128)/size;
        const auto y=(72.-(i/256+.5))/size;
        const auto z=-.9*y/.4;
        const auto d=std::sqrt(x*x+y*y+z*z);
        const auto disk=x*x+y*y;
        if (d<lit.ring.inner-1e-5 || d>lit.ring.outer+1e-5) CHECK(bare[i]==band[i]);
        if (disk<=1 && z<0) {
            CHECK(bare[i]==band[i]);
            if (d>lit.ring.inner && d<lit.ring.outer) ++back;
        } else if (bare[i]!=band[i]) {
            if (disk<=1) ++front; else ++sky;
        }
    }
    CHECK(front>100 && sky>100 && back>100);
    std::printf("ring_front=%u rear_occluded=%u outside=%u\n",front,back,sky);
    lit.ring.outer=1;
    THROWS_AS(std::invalid_argument,renderer.surface(camera,tiles.visible(),lit));
    std::printf("frames=96 ground_pixels=%llu near_boundary_differences=%llu holes=0\n",
        static_cast<unsigned long long>(samples),static_cast<unsigned long long>(seams));
} catch (const std::exception& e) {
    std::fprintf(stderr,"render: %s\n",e.what());
    return 1;
}
