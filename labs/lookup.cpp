#include "metrics.hpp"
#include <meridian/d3d11.hpp>
#include <meridian/time.hpp>
#include <array>
#include <string>

namespace {
using namespace lab;
using namespace meridian;
using namespace meridian::planet;
using namespace meridian::d3d11;
using U32=std::uint32_t;
using U64=std::uint64_t;
using U8=std::uint8_t;

// Identical indexed rasters, camera and visible leaves for both devices.
// Include real face boundaries, multiple levels, missing quadrants, partial
// blends, a disjoint footprint, and deliberate holes in the supplied data.
struct Pose {
    const char* name;
    Vec focus;
    double zoom;
    U8 level;
    bool mixed=false,scattered=false,hole=false;
};
constexpr std::array poses{
    Pose{"street",{0,0,1},-1.7,22},
    Pose{"seam",{1,.17,1},-1.5,21,true},
    Pose{"corner",{-1,-1,1},-.9,20,true},
    Pose{"district",{.41,1,-.35},4.4,15,true},
    Pose{"continent",{.05,-1,.37},11.7,8,true},
    Pose{"orbit",{1,1,-1},17.7,3,true},
    Pose{"sparse",{0,0,1},-1.7,22,false,true},
    Pose{"hole",{0,0,1},-1.7,22,false,false,true}
};
constexpr U32 capacity=Renderer::max_tile_slots;
constexpr U32 pink=pixels::rgba(0xff00ff);
void initialize(Renderer& renderer) {
    pixels::Palette ink{};
    for (U32 i=0;i<ink.size();++i) ink[i]=pixels::rgba(0x145531u+i*0xb090cu);
    renderer.palettes({&ink,1});
    std::array<U8,4096> page;
    for (U32 i=0;i<128;++i) {
        for (U32 j=0;j<page.size();++j)
            page[j]=static_cast<U8>(mix64(i*4096+j)&15);
        renderer.upload(i,page);
    }
}
U32 material(Cell c) {return static_cast<U32>(mix64(c.key())&127);}
std::vector<TileRef> footprint(const Camera& camera,const Pose& p) {
    std::vector<Cell> visible;
    if (p.hole) visible.push_back(Cell::locate(camera.frame().center(),p.level));
    else require(cover(camera,p.level,8.,capacity,visible),"lookup footprint too large");
    if (p.scattered) {
        visible.push_back({Face::pz,22,0,0});
        visible.push_back({Face::pz,22,(1u<<22)-1,(1u<<22)-1});
    }
    std::vector<TileRef> out;
    for (auto c:visible) {
        if (!p.mixed || mix64(c.key())%3) out.push_back({c,material(c),0.,false});
        else {
            auto children=c.children();
            const auto parent=material(c);
            for (U32 j=0;j<children.size();++j) {
                auto child=children[j];
                auto slot=material(child);
                if (slot==parent) slot^=1;
                if (j==0) out.push_back({child,parent,0.,true,UINT32_MAX,0.,true});
                else out.push_back({child,slot,0.,false,parent,j==1?.5:j==2?.125:0.});
            }
        }
    }
    require(!out.empty() && out.size()<=capacity,"mixed footprint exceeds slot limit");
    // Reordering must have no effect on either hierarchy.
    std::sort(out.begin(),out.end(),[](const auto& a,const auto& b){
        return mix64(a.cell.key())<mix64(b.cell.key());
    });
    return out;
}

void run(U32 width,U32 rounds,bool software) {
    const Viewport size{width,width*9/16};
    const auto device=software?Device::software:Device::hardware;
    Renderer root({size,capacity,nullptr,device,false});
    Renderer window({size,capacity,nullptr,device,true});
    initialize(root);
    initialize(window);
    std::cout<<"adapter="<<window.adapter()<<"\nlookup_width="<<width<<" height="<<size.height
             <<" software="<<software<<" rounds="<<rounds<<" poses="<<poses.size()
             <<" comparison_frames=2 wait_each=1\n";
    U64 pixels_checked=0,disagreements=0,empty=0,terminal=0;
    for (const auto& p:poses) {
        Camera camera(6'371'000,size,{},Frame{p.focus});
        camera.set_zoom(p.zoom);
        const auto leaves=footprint(camera,p);
        Lighting sun;
        if (p.zoom>10) {
            sun.shading=.8f;
            sun.atmosphere=.75f;
            sun.ring.opacity=.7f;
        }
        auto draw=[&](Renderer& r) {
            Stopwatch watch;
            r.begin(0);
            r.surface(camera,leaves,sun);
            r.wait();
            return watch.ms();
        };
        const auto first=draw(root);
        const auto reference=root.readback();
        const auto second=draw(window);
        const auto local=window.readback();
        require(reference.size()==local.size() && local.size()==U64{width}*size.height,
            "readback dimensions changed");
        U64 missing=0,changed=0;
        for (std::size_t i=0;i<reference.size();++i) {
            missing+=local[i]==pink;
            changed+=local[i]!=reference[i];
        }
        const auto a=root.stats(),b=window.stats();
        require(a.terrain_pages==leaves.size() && b.terrain_pages==a.terrain_pages &&
            b.direct_pages<=a.terrain_pages && b.max_tree_steps<=a.max_tree_steps &&
            a.max_tree_steps>=p.level,"inconsistent lookup counters");
        if (!p.mixed && !p.scattered)
            require(b.direct_pages==leaves.size() && b.max_tree_steps==0,"failed to shorten lookup");
        if (p.scattered) require(b.max_tree_steps>=16,"unbounded sparse window");
        std::cout<<"pose="<<p.name<<" pages="<<leaves.size()<<" root_nodes="<<a.surface_nodes
                 <<" local_nodes="<<b.surface_nodes<<" root_steps="<<a.max_tree_steps
                 <<" local_steps="<<b.max_tree_steps<<" direct="<<b.direct_pages
                 <<" mismatches="<<changed<<" holes="<<missing
                 <<" root_first_ms="<<first<<" local_first_ms="<<second<<std::endl;
        require(!changed && (p.hole?(missing && missing<local.size()):!missing),"lookup image mismatch");
        disagreements+=changed;
        pixels_checked+=local.size();
        empty+=missing;
        terminal+=b.direct_pages;
        Samples control,fast;
        control.data.reserve(rounds);
        fast.data.reserve(rounds);
        // Keep uploads, readback, and the two image checks out of timings.
        for (U32 i=0;i<rounds;++i) {
            if (i%2) {fast.add(draw(window));control.add(draw(root));}
            else {control.add(draw(root));fast.add(draw(window));}
        }
        control.print(std::string(p.name)+"_root");
        fast.print(std::string(p.name)+"_window");
    }
    memory();
    std::cout<<"pixels_checked="<<pixels_checked<<" mismatches="<<disagreements
             <<" deliberate_holes="<<empty<<" direct_pages="<<terminal<<" result=PASS\n";
}
}

int main(int argc,char** argv) try {
    require(argc<=4,"usage: lookup width rounds software");
    run(argc>1?lab::number(argv[1],256,7680):1920,argc>2?lab::number(argv[2],1,1000):24,
        argc>3 && lab::number(argv[3],0,1)!=0);
} catch (const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
