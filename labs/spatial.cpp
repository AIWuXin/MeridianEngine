#include "metrics.hpp"
#include <meridian/surface_index.hpp>
#include <meridian/time.hpp>
#include <numbers>
using namespace meridian;
using namespace meridian::planet;
using namespace lab;
using U32=std::uint32_t;
using U64=std::uint64_t;
int main(int argc,char** argv) try {
    constexpr double r=6'371'000;
    const U32 n=argc>1?number(argv[1],10000,5'000'000):1'000'000;
    const U32 frames=argc>2?number(argv[2],60,30000):360;
    std::cout<<"spatial objects="<<n<<" seed=707 viewport=1920x1080 warmup=0\n";
    std::vector<Anchor> all;
    all.reserve(n);
    std::vector<Frame> cities;
    auto u=[](U64 x){return (x&0xffffffffULL)/4294967296.;};
    for (U32 i=0;i<1024;++i) {
        auto key=draw(707,i,0,0);
        auto y=2*u(key)-1;
        auto z=std::sqrt(1-y*y);
        auto phi=u(key>>32)*std::numbers::pi*2;
        cities.emplace_back(Vec{z*std::sin(phi),y,z*std::cos(phi)});
    }
    for (U32 i=0;i<n;++i) {
        const auto town=i%1024;
        auto key=draw(707,i,7,1);
        auto v=cities[town].surface({800*u(key)-400,800*u(key>>32)-400},r);
        all.push_back({i,v,4.+(key%14),0,1});
    }
    for (U32 i=0;i<cities.size();++i)
        all.push_back({n+i,cities[i].center(),120'000.,0,2});
    Stopwatch build;
    SurfaceIndex index(std::move(all));
    std::cout<<"entries="<<index.size()<<" build_ms="<<build.ms()<<" storage_bytes="<<index.bytes()<<'\n';
    std::vector<Anchor> patch;
    for (U32 i=0;i<1024;++i) patch.push_back({i,cities[i].center(),12.,0,1});
    Stopwatch editing;
    auto updated=index.edited(patch);
    std::cout<<"edited="<<updated.pending_edits()<<" edit_ms="<<editing.ms()<<'\n';
    Camera camera(r,{1920,1080});
    std::vector<Sight> hits;
    std::vector<U64> near_ids;
    Samples query,around;
    U64 checked=0,visible=0,checksum=0,max_tested=0;
    for (U32 i=0;i<frames;++i) {
        auto& frame=cities[(i/60)%cities.size()];
        camera.focus(frame);
        camera.set_zoom(-.33+18.03*(i%60)/59.);
        Stopwatch watch;
        auto stats=updated.visible(camera,{.8,12,3},hits);
        query.add(watch.ms());
        checked+=stats.tested;
        visible+=stats.matched;
        max_tested=std::max(max_tested,stats.tested);
        require(!hits.empty() && hits.back().id>=n,"missing city");
        for (const auto& p:hits) checksum=mix64(checksum+p.id);
        Stopwatch disk;
        updated.nearby(frame.center(),100.,r,1,near_ids);
        around.add(disk.ms());
        require(!near_ids.empty() && near_ids.front()==(i/60)%cities.size(),"missing edit");
    }
    query.print("visible");
    around.print("near_100m");
    std::cout<<"candidates_mean="<<checked/frames<<" candidates_max="<<max_tested
             <<" matched_mean="<<visible/frames<<" checksum="<<checksum<<" result=PASS\n";
    memory();
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
