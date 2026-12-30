#include "art.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace {
using namespace lab;
using namespace meridian::pixels;
using U32=std::uint32_t;
using U64=std::uint64_t;
using FrameData=std::vector<U32>;
constexpr planet::Viewport size{2560,1440};
constexpr U32 background=rgba(0x223946);

struct Changes {
    U64 changed=0,absolute=0,strong=0;
    void add(const FrameData& a,const FrameData& b) {
        require(a.size()==size.width*size.height && b.size()==a.size(),"bad readback");
        for (std::size_t i=0;i<a.size();++i) if (a[i]!=b[i]) {
            unsigned cost=0;
            for (unsigned shift:{0u,8u,16u})
                cost+=static_cast<unsigned>(std::abs(static_cast<int>((a[i]>>shift)&255)-
                    static_cast<int>((b[i]>>shift)&255)));
            changed+=cost!=0;
            strong+=cost>=96;
            absolute+=cost;
        }
    }
};
using Row=std::vector<Sprite>;
FrameData draw_frame(d3d11::Renderer& gpu,const Art& art,const Row& row,MipFilter filter) {
    Batch batch;
    batch.begin(size.width,size.height);
    for (const auto& s:row) require(batch.add(s,art.mips,filter),"sprite unexpectedly culled");
    gpu.begin(background);
    gpu.sprites(batch.finish());
    require(gpu.stats().draw_calls==1 && gpu.stats().instances==row.size(),"instance count");
    return gpu.readback();
}
void original(d3d11::Renderer& gpu,const Art& art) {
    U32 verified=0;
    for (auto scale:{1u,2u}) {
        Row page;
        auto flush=[&] {
            if (page.empty()) return;
            require(draw_frame(gpu,art,page,MipFilter::single)==draw_frame(gpu,art,page,MipFilter::blend),
                "native or double-size art changed");
            verified+=static_cast<U32>(page.size());
            page.clear();
        };
        U32 x=0,y=0,h=0;
        for (const auto& entry:art.sprites) {
            const auto r=entry.second.texels;
            const auto w=r.width*scale,t=r.height*scale;
            require(w<=size.width && t<=size.height,"oversize fixture");
            if (x+w>size.width) {x=0;y+=h;h=0;}
            if (y+t>size.height) {flush();x=y=h=0;}
            const auto k=static_cast<float>(scale);
            page.push_back({{r,0,0},{0,0,page.size()},static_cast<float>(x),static_cast<float>(y),k,k});
            x+=w;
            h=std::max(t,h);
        }
        flush();
    }
    require(verified==2*art.sprites.size(),"missing native comparison");
    std::cout<<"native_and_double="<<verified<<" equal_pixels=1\n";
}

// Bracket each original hard cut with the same pair of extents for both
// filters. Also sample the new transition boundaries to catch relocated
// discontinuities. No terrain, other occluders or camera interpolation.
void brackets(d3d11::Renderer& gpu,const Art& art) {
    constexpr float epsilon=1.f/16384;
    for (unsigned point=0;point<3;++point) {
        std::array<Changes,2> sums{};
        U32 samples=0;
        for (unsigned level=0;level<5;++level) {
            Row above,below;
            auto collect=[&] {
                if (above.empty()) return;
                for (auto filter:{MipFilter::single,MipFilter::blend}) {
                    auto a=draw_frame(gpu,art,above,filter);
                    auto b=draw_frame(gpu,art,below,filter);
                    sums[filter==MipFilter::blend].add(a,b);
                }
                above.clear();
                below.clear();
            };
            for (const auto& entry:art.sprites) {
                auto r=entry.second.texels;
                auto w=r.width,h=r.height;
                for (unsigned i=0;i<level;++i) {w=(w+1)/2;h=(h+1)/2;}
                if (w==1 && h==1) continue;
                const auto jump=std::min({.5f,static_cast<float>((w+1)/2)/(1.25f*static_cast<float>(r.width)),
                    static_cast<float>((h+1)/2)/(1.25f*static_cast<float>(r.height))});
                const auto middle=point ? (point==1?.35f:.45f)/static_cast<float>(1u<<level) : jump;
                const auto lo=middle*(1-epsilon),hi=middle*(1+epsilon);
                const auto index=static_cast<unsigned>(above.size());
                const auto x=static_cast<float>((index%10)*256);
                const auto y=static_cast<float>((index/10)*144);
                require(hi*static_cast<float>(r.width)<=256 && hi*static_cast<float>(r.height)<=144 && index<100,"overlap in test");
                above.push_back({{r,0,0},{0,0,index},x,y,hi,hi});
                below.push_back({{r,0,0},{0,0,index},x,y,lo,lo});
                ++samples;
                if (above.size()==100) collect();
            }
            collect();
        }
        const auto [single,mixed]=sums;
        std::cout<<"bracket="<<point<<" pairs="<<samples<<" epsilon_denominator=16384"
            <<" single_rgb_delta="<<single.absolute<<" blend_rgb_delta="<<mixed.absolute
            <<" single_changed="<<single.changed<<" blend_changed="<<mixed.changed
            <<" single_strong="<<single.strong<<" blend_strong="<<mixed.strong<<'\n';
        if (!point) require(single.strong && mixed.absolute<single.absolute &&
            mixed.strong<single.strong,"no reduction at mip changes");
    }
}
struct Timing {Samples elapsed;U64 draws=0,instances=0,mixed=0;};
void benchmark(d3d11::Renderer& gpu,const Art& art,U32 count,U32 repeat) {
    const std::array shapes{art["villa0"],art["villa3"],art["villa5"],art["hall"],
        art["tower0"],art["field1"],art["well"],art["olive"]};
    std::array<Timing,2> results;
    Batch batch;
    batch.reserve(count);
    for (const auto filter:{MipFilter::single,MipFilter::blend,MipFilter::blend,MipFilter::single}) {
        auto& r=results[filter==MipFilter::blend];
        for (U32 frame=0;frame<repeat;++frame) {
            // Same pan-free scale ramp, order, anchors, background and GPU
            // completion barrier in both modes. Readbacks are outside timing.
            const auto progress=static_cast<double>(frame)/(repeat-1);
            const auto k=static_cast<float>(.28+.21*std::cos(std::numbers::pi*progress));
            Stopwatch timer;
            gpu.begin(background);
            batch.begin(size.width,size.height);
            for (U32 i=0;i<count;++i) {
                const auto& sprite=shapes[i%shapes.size()];
                const auto x=100+(i*8719u)%(size.width-200);
                const auto y=100+(i*2903u)%(size.height-200);
                const auto scale=k*(.8f+.05f*static_cast<float>((i/8)%9));
                require(batch.add({sprite,{0,static_cast<std::int32_t>(y),i},
                    static_cast<float>(x),static_cast<float>(y),scale,scale,i%3},
                    art.mips,filter),"lost sprite");
            }
            auto draw=batch.finish();
            gpu.sprites(draw);
            gpu.wait();
            r.elapsed.add(timer.ms());
            r.draws+=gpu.stats().draw_calls;
            r.instances+=draw.size();
            r.mixed+=std::count_if(draw.begin(),draw.end(),[](const auto& q){return q.mip.weight>0;});
        }
    }
    for (unsigned i=0;i<2;++i) {
        const auto& r=results[i];
        require(r.draws==repeat*2 && r.instances==U64{count}*r.draws && (r.mixed>0)==(i!=0),
            "invalid timing pass");
        std::cout<<"filter="<<i<<" draws="<<r.draws<<" instances="<<r.instances
            <<" blended="<<r.mixed<<'\n';
        r.elapsed.print(i?"blend_draw":"single_draw");
    }
}
} // namespace
int main(int argc,char** argv) try {
    auto count=argc>1?number(argv[1],1,100'000):4096u;
    auto repeat=argc>2?number(argv[2],8,2000):96u;
    d3d11::Renderer gpu({size,64});
    std::cout<<"levels sprites="<<count<<" frames_per_pass="<<repeat
        <<" sequence=ABBA viewport=2560x1440 adapter="<<gpu.adapter()<<'\n';
    Art art(gpu,std::filesystem::absolute(argv[0]).parent_path()/"coast.atlas");
    original(gpu,art);
    brackets(gpu,art);
    benchmark(gpu,art,count,repeat);
    memory();
    std::cout<<"result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
