#include "city_layer.hpp"
#include <array>
#include <filesystem>
#include <functional>
#include <iostream>
#include <numeric>

// Compare the static street band with the original full resubmission path.
// The terrain and the overlay may move independently. Readback is only
// performed by the equality oracle, outside the timed batches.
namespace {
using namespace lab;
using namespace lab::city;
constexpr U32 prefix=0x30000000;
struct Check {
    d3d11::Renderer& gpu;
    const Art& art;
    District site;
    CityLayer direct,retained;
    Camera camera;
    U32 comparisons{},picks{},hits{},reused{};
    U64 pixels_checked{};
    U32 chosen{},light{};
    bool ferry{};
    pixels::MipFilter filter=pixels::MipFilter::blend;
    std::span<const pixels::Sprite> actors;

    Check(d3d11::Renderer& device,const Art& art_in,Viewport size)
        :gpu(device),art(art_in),direct(art),retained(art),camera(terrain::radius,size) {
        direct.reuse_detail=false;
    }
    void focus(Point pt,double tile) {
        camera.focus(Frame{terrain::crossing_frame.surface(grid.offset(pt),terrain::radius),
                           terrain::crossing_frame.up()});
        camera.set_zoom(grid.zoom_for(camera,tile));
    }
    void draw(CityLayer& layer,U32 i) const {
        gpu.begin(pixels::rgba(i%2?0x7b482f:0x1a5164));
        layer.draw(gpu,site.view,camera,light,ferry,prefix,chosen,filter,actors);
        // A changing symbol above the retained layer must never freeze.
        const auto v=camera.viewport();
        const pixels::Instance marker{float(i*13%v.width),float(i*7%v.height),12,12,
                                      art.inks[7].texels,0,.875f};
        gpu.sprites(std::span{&marker,1});
    }
    void compare(bool expect_hit) {
        draw(direct,comparisons);
        const auto reference=gpu.readback();
        draw(retained,comparisons);
        const auto result=gpu.readback();
        if (reference!=result || expect_hit!=retained.stats.reused) {
            auto diffs=std::inner_product(reference.begin(),reference.end(),result.begin(),
                U64{},std::plus<>{},std::not_equal_to<>{});
            std::cerr<<"comparison="<<comparisons<<" mismatches="<<diffs
                <<" reuse="<<retained.stats.reused<<" expected="<<expect_hit<<'\n';
            throw std::runtime_error("incorrect retained layer");
        }
        pixels_checked+=reference.size();
        ++comparisons;
        if (expect_hit) {
            ++reused;
            require(gpu.stats().instances==1 && !retained.stats.returned &&
                    !retained.stats.submitted,"redundant static geometry");
        }
        auto a=direct.stats.selected,b=retained.stats.selected;
        require(bool(a)==bool(b) && (!a || (a->x==b->x && a->y==b->y)),"selection changed");
        const auto v=camera.viewport();
        for (U32 y=1;y<=3;++y) for (U32 x=1;x<=5;++x) {
            auto px=v.width*x/6,py=v.height*y/4;
            auto expected=direct.pick(camera,prefix,px,py);
            require(retained.pick(camera,prefix,px,py)==expected,"hit mismatch");
            ++picks;
            hits+=expected!=0;
        }
    }
    void repeat() {
        compare(false);
        compare(true);
    }
    void verify() {
        const auto id=site.places.landmarks[2];
        const auto r=*site.plan.find(id);
        auto p=center(r.plot);
        chosen=prefix+id;
        focus(p,13.5);
        repeat();
        require(retained.stats.selected.has_value(),"selection missing");
        focus(p+Point{.02,-.015},13.5);
        repeat();
        focus(p+Point{.02,-.015},13.501);
        repeat();
        chosen=0;
        repeat();
        filter=pixels::MipFilter::single;
        repeat();
        light=2;
        repeat();
        require(site.apply(std::array{SiteEdit{r,{}}}),"remove landmark");
        repeat();
        require(site.history(false),"restore landmark");
        repeat();
        light=0;
        filter=pixels::MipFilter::blend;
        focus(center(site.plan.find(refuge)->plot),12.);
        repeat();
        ferry=true;
        repeat();
        const auto size=camera.viewport();
        const pixels::Sprite actor{art["step0"],{3,1,1},float(size.width/2),float(size.height/2),
                                   1,1,0,1,true,1};
        actors=std::span{&actor,1};
        compare(false);
        compare(false);
        actors={};
        repeat();
        const Viewport odd{size.width-7,size.height-5};
        gpu.resize(odd);
        camera.resize(odd);
        repeat();
        gpu.resize(size);
        camera.resize(size);
        repeat();
        retained.discard();
        require(!retained.screen_bytes(),"discard did not free screen");
        repeat();
        focus(p,7.);
        compare(false);
        focus(p,18.);
        compare(false);
        ferry=false;
        focus({0,-62},13.5);
        repeat();
        require(hits && retained.screen_bytes()==U64{size.width}*size.height*4,"coverage");
        std::cout<<"compared="<<comparisons<<" pixels="<<pixels_checked<<" mismatches=0 picks="<<picks
                 <<" hits="<<hits<<" reused="<<reused<<" detail_bytes="<<retained.screen_bytes()
                 <<" moved=1 zoomed=1 actors=1 resized=1 edited=1 restored=1 theme=1 ferry=1\n";
    }
    void bench(U32 n) {
        Samples refresh,hold,cpu_refresh,cpu_hold;
        U64 submitted=0,saved=0,bytes=0,less=0;
        // Reverse order in the second half. Every frame has the same
        // background and overlay as its partner, including the first one.
        for (bool keep:{false,true,true,false}) {
            auto& layer=keep?retained:direct;
            for (U32 i=0;i<n;++i) {
                Stopwatch watch;
                draw(layer,i);
                const auto submit=watch.ms();
                gpu.wait();
                const auto elapsed=watch.ms();
                require(layer.stats.reused==keep,"unexpected timed invalidation");
                const auto frame=gpu.stats();
                (keep?hold:refresh).add(elapsed);
                (keep?cpu_hold:cpu_refresh).add(submit);
                (keep?saved:submitted)+=frame.instances;
                (keep?less:bytes)+=frame.uploaded_bytes;
            }
        }
        require(submitted>saved && saved==2*n && bytes>less,"nothing retained");
        cpu_refresh.print("cpu_direct");
        cpu_hold.print("cpu_retained");
        refresh.print("direct");
        hold.print("retained");
        std::cout<<"direct_submitted="<<submitted<<" retained_submitted="<<saved
                 <<" direct_upload="<<bytes<<" retained_upload="<<less<<'\n';
    }
};
}
int main(int argc,char** argv) try {
    const auto width=argc>1?number(argv[1],640,3840):1920;
    const auto count=argc>2?number(argv[2],0,3000):120;
    const bool software=argc>3 && number(argv[3],0,1);
    require(argc<=4,"extra argument");
    const Viewport size{width,width*9/16};
    d3d11::Renderer gpu({size,6,nullptr,software?d3d11::Device::software:d3d11::Device::hardware});
    std::cout<<"retention w="<<size.width<<" h="<<size.height<<" repeats="<<count
             <<" software="<<software<<" adapter="<<gpu.adapter()<<std::endl;
    Art art(gpu,std::filesystem::absolute(argv[0]).parent_path()/"coast.atlas");
    Check subject(gpu,art,size);
    subject.verify();
    if (count) subject.bench(count);
    memory();
    std::cout<<"result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<"retention: "<<e.what()<<'\n';
    return 1;
}
