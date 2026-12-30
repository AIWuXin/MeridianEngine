#include "scene.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <numbers>

namespace {
using namespace lab;
using city::grid;
using city::center;
using city::refuge;
using Image=std::vector<U32>;
constexpr auto background=pixels::rgba(0x72583b);

Frame above(Point p) {
    return Frame{terrain::crossing_frame.surface(grid.offset(p),terrain::radius),
        terrain::crossing_frame.up()};
}

void check(d3d11::Renderer& gpu,Scene& scene) {
    auto& site=scene.city_site;
    auto& layer=scene.city_layer;
    const auto base=site.view;
    const auto first=site.plan.patch();
    auto& lens=scene.camera;
    const auto size=lens.viewport();
    U64 changed=0,redrawn=0;
    U32 comparisons=0,hits=0;
    Samples cost;
    auto raster=[&](const SiteView& view,bool ferry=false,U32 theme=0) {
        gpu.begin(background);
        layer.draw(gpu,view,lens,theme,ferry,Scene::block_id,0);
        return gpu.readback();
    };
    const auto focus=[&](const SiteRecord& r,double tile=7.75) {
        lens.focus(above(center(r.plot)));
        lens.set_zoom(grid.zoom_for(lens,tile));
    };
    auto equal=[&](const Image& a,const Image& b) {
        if (a!=b) {
            U64 n=0;
            for (std::size_t i=0;i<a.size();++i) if (a[i]!=b[i]) {
                if (n<30) std::cerr<<"pos="<<i%size.width<<","<<i/size.width<<" local="<<std::hex
                    <<a[i]<<" full="<<b[i]<<std::dec<<'\n';
                ++n;
            }
            std::cerr<<"unequal_pixels="<<n<<" comparison="<<comparisons<<'\n';
            throw std::runtime_error("local redraw differs from full redraw");
        }
        ++comparisons;
    };
    auto update=[&](const SiteView& view,bool ferry=false) {
        gpu.begin(background);
        Stopwatch t;
        layer.prime(gpu,view,0,ferry);
        gpu.wait();
        cost.add(t.ms());
        const auto write=gpu.stats().cached_pixels;
        require(write && write<=131072,"unexpected city update area");
        redrawn+=write;
        return raster(view,ferry);
    };
    auto verify=[&](const Image& result,const SiteView& view,bool ferry=false) {
        layer.discard();
        equal(result,raster(view,ferry));
        require(gpu.stats().cached_pixels==5120u*2560u,"full redraw did not rebuild cache");
    };
    auto different=[&](const Image& a,const Image& b) {
        U64 diff=0;
        for (std::size_t i=0;i<a.size();++i) diff+=a[i]!=b[i];
        require(diff!=0,"an edited feature is invisible");
        changed+=diff;
    };
    const auto& ids=site.places;
    const std::array cases{ids.landmarks[2],ids.gates[2],ids.towers.back(),
        ids.homes[ids.homes.size()/2],ids.wells[3],ids.landmarks[1]};
    // No clocks or terrain in the image equality oracle. Its only inputs
    // are an immutable city version, camera, ferry flag and lighting.
    for (const auto id:cases) {
        auto old=*site.plan.find(id);
        focus(old);
        const auto before=raster(base);
        const auto p=old.plot;
        require(base.at(p.x,p.y)==old,"stale hit before edit");
        const std::array edits{SiteEdit{old,{}}};
        require(site.apply(edits) && !site.view.at(p.x,p.y) && base.at(p.x,p.y)==old,
            "snapshot isolation");
        auto cut=site.view;
        auto after=update(cut);
        different(before,after);
        verify(after,cut);
        require(site.history(false),"cannot undo edit");
        equal(before,update(site.view));
        require(site.history(true),"cannot redo edit");
        equal(after,update(site.view));
        require(site.restore(first),"cannot recover base");
        equal(before,update(site.view));
    }
    // No edit in SitePlan: the image must still change at the quay.
    auto quay=*site.plan.find(refuge);
    focus(quay);
    const auto normal=raster(base);
    const auto pier=update(base,true);
    different(normal,pier);
    verify(pier,base,true);
    equal(normal,update(base));
    const auto night=raster(base,false,2);
    different(normal,night);
    equal(normal,raster(base));
    const auto hitId=ids.landmarks[2];
    const auto mark=*site.plan.find(hitId);
    for (double zoom:{1.45,3.,7.5,9.,10.,11.,12.,13.,14.,15.,20.,32.,48.,64.}) {
        focus(mark,zoom);
        gpu.begin(background);
        layer.draw(gpu,base,lens,0,false,Scene::block_id,Scene::block_id+hitId);
        const auto pick=layer.pick(lens,Scene::block_id,size.width/2,size.height/2);
        require(pick==Scene::block_id+hitId && layer.marker(lens,mark),"zoom lost selection");
        require(!gpu.stats().cached_pixels,"unchanged view rebaked");
        ++hits;
    }
    lens.focus(Frame(-terrain::crossing_frame.center()));
    gpu.begin(background);
    layer.draw(gpu,base,lens,0,false,Scene::block_id,Scene::block_id+hitId);
    require(!gpu.stats().instances && !gpu.stats().composites &&
            !layer.pick(lens,Scene::block_id,size.width/2,size.height/2),"back hemisphere visible");
    cost.print("update_and_gpu_wait");
    std::cout<<"redraws="<<cost.data.size()<<" redrawn_pixels="<<redrawn<<" changed_pixels="<<changed
             <<" equal_images="<<comparisons<<" zoom_picks="<<hits
             <<" old_view_intact=1 ferry=1 night=1 hidden_far_side=1\n";
}

void timing(d3d11::Renderer& gpu,Scene& scene,U32 count) {
    // Fix the busy bridge independently of renderer progress. Do not
    // include simulation throughput or GPU readback in these timings.
    Crossing live(42);
    for (unsigned i=0;i<141;++i) live.step(true);
    TrafficFrame current;
    extract(live,current);
    auto& cam=scene.camera;
    const auto& site=scene.city_site;
    const auto focus=center(site.plan.find(site.places.landmarks[2])->plot);
    const auto budget=streaming::allowance(cam.viewport());
    const auto pose=[&](double u) {
        const auto phase=(1.-std::cos(u*Scene::tau))*.5;
        const auto tile=std::exp2(std::lerp(std::log2(64.),std::log2(1.15),phase));
        cam.set_zoom(grid.zoom_for(cam,tile));
        const auto across=terrain::ramp(.12,.88,u);
        cam.focus(above(focus*(1.-across)+Point{12*std::sin(u*Scene::tau),18*std::sin(u*2*Scene::tau)}));
    };
    scene.selected=0;
    pose(0);
    require(scene.prime_terrain(),"failed to prepare the first frame");
    scene.render(14.,budget.issue,budget.upload,&current,.4);
    gpu.wait();
    Samples cpu,wall,detail,blend,cache;
    U64 peak=0,queried=0,visible=0,peakSprite=0,over=0,coarse=0,pending=0;
    for (U32 i=0;i<count;++i) {
        Stopwatch t;
        const double u=static_cast<double>(i)/(count-1);
        pose(u);
        scene.render(14.+u*3,budget.issue,budget.upload,&current,.4);
        const auto before=t.ms();
        gpu.wait();
        const auto dt=t.ms();
        cpu.add(before);
        wall.add(dt);
        const auto& info=scene.city_layer.stats;
        (info.detail==1.f?detail:info.detail==0.f?cache:blend).add(dt);
        peak=std::max<U64>(peak,info.returned);
        queried+=info.returned;
        visible+=info.submitted;
        peakSprite=std::max<U64>(peakSprite,gpu.stats().instances);
        over+=dt>1000./60.;
        coarse+=scene.stream.stats().fallbacks!=0;
        pending+=scene.stream.backlog()!=0;
        require(!gpu.stats().cached_pixels,"camera caused city rebuild");
    }
    require(!cache.data.empty() && !detail.data.empty() && !blend.data.empty() && visible>0,
        "missing scale transition");
    cpu.print("city_cpu");
    wall.print("city_frame");
    detail.print("city_close");
    blend.print("city_blend");
    cache.print("city_far");
    std::cout<<"tick="<<current.tick<<" agents="<<current.agents.size()<<" peak_instances="<<peakSprite
        <<" checked="<<queried<<" submitted="<<visible<<" peak_candidates="<<peak<<" over_60hz="<<over
        <<" coarse_frames="<<coarse<<" pending_frames="<<pending<<" camera_rebakes=0\n";
}
} // namespace
int main(int argc,char** argv) try {
    const auto width=argc>1?number(argv[1],960,7680):1920;
    const auto count=argc>2?number(argv[2],60,30000):480;
    const auto mode=argc>3?number(argv[3],0,2):0u;
    const Viewport size{width,width*9/16};
    d3d11::Renderer gpu({size,Scene::slots});
    std::cout<<"metropolis w="<<size.width<<" h="<<size.height<<" frames="<<count
        <<" mode="<<mode<<" adapter="<<gpu.adapter()<<'\n';
    Stopwatch start;
    Scene scene(gpu,size,std::filesystem::absolute(argv[0]).parent_path()/"coast.atlas",3);
    gpu.wait();
    const auto ms=start.ms();
    const auto& site=scene.city_site;
    const auto& list=site.places;
    const auto area=site.view.coverage();
    std::cout<<std::fixed<<std::setprecision(6)<<"plots="<<area.plots<<" occupied="<<area.cells
        <<" homes="<<list.homes.size()<<" wells="<<list.wells.size()<<" gates="<<list.gates.size()
        <<" towers="<<list.towers.size()<<" landmarks="<<list.landmarks.size()
        <<" image_bytes="<<scene.city_layer.bytes()<<" view_bytes="<<site.view.bytes()
        <<" layout="<<list.digest<<" scene_init_ms="<<ms<<std::endl;
    if (mode!=1) check(gpu,scene);
    if (mode!=2) timing(gpu,scene,count);
    memory();
    std::cout<<"result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<"metropolis: "<<e.what()<<'\n';
    return 1;
}
