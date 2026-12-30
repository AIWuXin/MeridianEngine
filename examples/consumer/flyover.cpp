// An application loop with no window, imported art or lab headers. The
// artificial timestamps make the presentation stall exactly repeatable.
#include <meridian/publication.hpp>
#include <meridian/stream.hpp>
#include <meridian/pixels.hpp>
#include <meridian/transit.hpp>
#ifdef CONSUMER_D3D11
#include <meridian/d3d11.hpp>
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using namespace meridian;
using namespace meridian::planet;
using U32=std::uint32_t;
void check(bool ok) { if (!ok) throw std::logic_error("host invariant"); }

struct Town {
    Transit bridge{2,{{0,1,{5,1}}}};
    std::vector<Arrival> receipts;
    void step() {
        const auto t=bridge.now();
        if (t==72 || t==100) bridge.change(0,{5,t==72?0u:1u});
        if (t<200) check(bridge.submit({t+1,0,1}));
        for (auto a:bridge.step()) receipts.push_back(a);
    }
};
struct Picture {
    Tick tick{};
    std::size_t active{},arrived{};
    GridPoint address{};
};
constexpr Viewport size{640,360};
constexpr U32 slots=512;
const Frame origin{{1,.25,1}}; // The focus is on a cube-face seam.
constexpr IsoGrid grid{4};

class View {
    static Camera near_view() {
        Camera start{3'100'000.,size,{},origin};
        start.set_zoom(grid.zoom_for(start,64));
        return start;
    }
    Camera camera=near_view();
    Flight route{camera,origin,camera.lens().max_zoom};
    TileStream tiles{{slots,32,22},64*64,0,[](Cell,std::span<std::uint8_t> dst) {
        std::fill(dst.begin(),dst.end(),std::uint8_t{}); // Uniform test terrain.
    }};
    std::array<bool,slots> filled{};
    pixels::Batch batch;
    std::array<std::uint8_t,32*16> diamond{};
    std::array<pixels::Palette,2> ink{};
#ifdef CONSUMER_D3D11
    d3d11::Renderer gpu{{size,slots,nullptr,d3d11::Device::software}};
#endif
    void upload(U32 slot,std::span<const std::uint8_t> data) {
        check(data.size()==4096);
        filled.at(slot)=true;
#ifdef CONSUMER_D3D11
        gpu.upload(slot,data);
#endif
    }
public:
    View() {
        for (auto& row:ink) row[0]=pixels::rgba(0x488c8f);
        ink[0][1]=pixels::rgba(0xfecc6c);
        ink[1][1]=pixels::rgba(0xd04f32);
        for (int y=0;y<16;++y) for (int x=0;x<32;++x) {
            const bool inside=std::abs(2*x-31)+2*std::abs(2*y-15)<32;
            diamond[32*y+x]=inside?1:pixels::clear;
        }
#ifdef CONSUMER_D3D11
        gpu.palettes(ink);
        gpu.atlas(32,16,diamond);
#endif
        tiles.roots([this](U32 slot,auto data){upload(slot,data);});
    }
    void render(const Picture& state,double progress) {
        route.sample(camera,progress);
        const auto leaves=tiles.update(camera,8,8,[this](U32 slot,auto data){upload(slot,data);});
        bool covered=false;
        for (const auto& t:leaves) {
            check(filled.at(t.slot));
            if (t.cell==Cell::locate(origin.center(),t.cell.level)) covered=true;
        }
        check(covered && grid.pick(camera,origin,camera.center())==state.address);
        const auto p=camera.project(grid.anchor(origin,camera.radius(),state.address));
        check(p.visible && state.active+state.arrived==std::min<Tick>(state.tick,200));
        const auto scale=std::max(.25f,2.f*float(std::exp2(grid.zoom_for(camera,64)-camera.zoom())));
        // A fixed-size symbol takes over as the tile becomes illegibly small.
        const U32 color=state.active>10?1u:0u;
        batch.begin(size.width,size.height);
        check(batch.add({{{0,0,32,16},16,8},{0,0,1},float(p.pixel.x),float(p.pixel.y),
                         scale,scale,color,1,true,17}));
        const auto draw=batch.finish();
        check(draw.size()==1);
        if (progress==0) check(draw[0].width==64 && draw[0].height==32 && camera.compression()==.5);
        if (progress==1) check(!camera.pick({0,0}) && camera.compression()==1.);
        auto hit=batch.pick(320,180,{32,16,diamond,ink});
        check(hit && hit->token==17);
#ifdef CONSUMER_D3D11
        gpu.begin(0);
        gpu.surface(camera,leaves);
        gpu.sprites(draw);
        const auto frame=gpu.readback();
        check(frame.at(180*size.width+320)==ink[color][1]);
        check(std::find(frame.begin(),frame.end(),pixels::rgba(0xff00ff))==frame.end());
#endif
    }
};

void fly(const Town& expected) {
    Town city;
    View view;
    FixedClock clock(10);
    Publication<Picture,2> output;
    Publication<Picture,2>::Read held;
    using namespace std::chrono;
    nanoseconds previous{};
    U32 frames=0;
    Tick peak_due=0;
    for (U32 i=0;i<=180;++i) {
        if (i>48 && i<=78) continue; // Half a second without a presentation.
        const auto stamp=nanoseconds{1'000'000'000LL*i/60};
        clock.accrue(stamp-previous,8);
        previous=stamp;
        for (U32 budget=4;budget && clock.due();--budget) {
            city.step();
            clock.consume(1);
        }
        peak_due=std::max(peak_due,clock.due());
        const bool published=output.publish([&](Picture& f) {
            f={city.bridge.now(),city.bridge.counts().total(),city.receipts.size(),{0,0}};
        });
        // With two slots, keeping an old frame pins the only writable one
        // after one more update. Simulation is independent of publication.
        check(published==(i<14 || i>24));
        auto current=output.latest();
        view.render(*current,i<=90?i/90.:(180-i)/90.);
        if (i==12) held=output.latest();
        if (i==24) { check(held->tick==16 && current->tick==17); held={}; }
        ++frames;
    }
    check(city.bridge.now()==240 && !city.bridge.counts().total() && city.receipts==expected.receipts);
    check(peak_due>30 && clock.due()==0 && output.skipped()==11 && frames==151);
    std::cout<<"frames="<<frames<<" held_back="<<output.skipped()<<" peak_due="<<peak_due
             <<" final_due="<<clock.due()<<" arrivals="<<city.receipts.size()<<'\n';
}
}
int main() {
    Town reference;
    for (int i=0;i<240;++i) reference.step();
    check(reference.receipts.size()==200);
    fly(reference);
}
