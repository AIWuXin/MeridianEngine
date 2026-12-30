#include "metrics.hpp"
#include "terrain.hpp"
#include <meridian/executor.hpp>
#include <meridian/flood.hpp>
#include <meridian/time.hpp>
#include <array>
#include <numeric>

namespace {
using namespace lab;
using namespace meridian;
using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;

void river_check() {
    using namespace terrain;
    auto at=[](double x,double y) {
        return crossing_frame.surface(crossing_grid.offset(
            {x/crossing_grid.metres,y/crossing_grid.metres}),radius);
    };
    unsigned wet=0,dry=0;
    for (int y=-108'000;y<=130'000;y+=10) {
        const auto [center,width]=river(y);
        auto dir=at(center,y);
        auto x=dir.x*radius,v=dir.y*radius;
        require(height(dir,x,v,std::hypot(x,v))<0. && sample(dir)<7,"disconnected river bed");
        ++wet;
        if (y<=50'000) for (double side:{-1.,1.}) {
            dir=at(center+width*1.5*side,y);
            x=dir.x*radius;
            v=dir.y*radius;
            require(height(dir,x,v,std::hypot(x,v))>0. && sample(dir)>=7,"missing river bank");
            ++dry;
        }
    }
    for (double y:{8.,24.,40.}) for (double x:{31.,31.5,32.}) {
        const auto dir=crossing_frame.surface(crossing_offset(x,y),radius);
        require((sample(dir)<7)==(x==31.5),"bridge stops do not match water");
    }
    std::cout<<"river_channel_wet="<<wet<<" dry_banks="<<dry<<" bridge_checks=9\n";
}
void verify(const FloodMap& f,std::span<const Elevation> ground,CellIndex ocean,Elevation z) {
    auto grid=f.grid();
    std::vector<std::uint8_t> wet(grid.size(),0);
    std::vector<CellIndex> queue{ocean};
    require(ground[ocean]<=z,"dry initial outlet");
    wet[ocean]=1;
    for (std::size_t i=0;i<queue.size();++i) {
        for (auto n:grid.neighbors(queue[i])) {
            if (n==no_cell || wet[n] || ground[n]>z) continue;
            wet[n]=1;
            queue.push_back(n);
        }
    }
    U64 sheltered=0;
    for (CellIndex i=0;i<grid.size();++i) {
        require(f.wet(i,z)==bool(wet[i]),"disconnected flood");
        sheltered+=ground[i]<=z && !wet[i];
    }
    require(f.connected(z).size()==queue.size(),"prefix mismatch");
    std::cout<<"stage_dm="<<z<<" connected="<<queue.size()<<" protected="<<sheltered
             <<" independent_bfs=PASS\n";
}

void global(std::uint8_t level,U32 lanes) {
    const auto grid=Lattice::globe(level);
    std::vector<Elevation> ground(grid.size());
    Executor workers(lanes);
    Stopwatch timer;
    workers.run(grid.size(),4096,[&](U32,Range range) {
        for (CellIndex i=range.begin;i<range.end;++i) {
            const auto p=grid.cell(i).sample();
            ground[i]=static_cast<Elevation>(std::lround(terrain::global(p)*30000));
        }
    });
    const auto generation=timer.ms();
    const auto ocean=static_cast<CellIndex>(std::min_element(ground.begin(),ground.end())-ground.begin());
    Stopwatch build;
    FloodMap map(grid,ground,std::array{ocean});
    const auto build_ms=build.ms();
    require(map.connected(sealed).size()==grid.size(),"sphere seam disconnected");
    std::cout<<"globe_level="<<unsigned(level)<<" samples="<<grid.size()<<" outlet="<<ocean
             <<" generation_lanes="<<lanes<<" generation_ms="<<generation<<" build_lanes=1 build_ms="
             <<build_ms<<" map_bytes="<<map.storage_bytes()<<'\n';
    for (auto z:{-90,0,90}) verify(map,ground,ocean,z);
    std::vector<U64> weight(grid.size());
    for (CellIndex i=0;i<grid.size();++i) weight[i]=(i%31)+1;
    Stopwatch sum;
    auto all=map.accumulate(weight);
    const auto sum_ms=sum.ms();
    require(all.at(ocean)==std::accumulate(weight.begin(),weight.end(),U64{}),"lost upstream units");
    std::vector<std::uint8_t> wet(grid.size(),0);
    for (auto i:map.connected(-90)) wet[i]=1;
    U64 changes=0;
    Samples cost;
    cost.data.reserve(360);
    Elevation current=-90;
    for (int i=0;i<360;++i) {
        const auto next=current+(i<180?1:-1);
        Stopwatch refresh;
        const auto set=map.changes(current,next);
        for (auto id:set) wet[id]=static_cast<std::uint8_t>(next>current);
        cost.add(refresh.ms());
        current=next;
        changes+=set.size();
    }
    for (CellIndex i=0;i<grid.size();++i)
        require(bool(wet[i])==map.wet(i,-90),"cycle drift");
    require(changes==2*map.changes(-90,90).size(),"missed shoreline");
    std::cout<<"accumulate_ms="<<sum_ms<<" source_total="<<all[ocean]
             <<" updated_samples="<<changes<<" full_scan_samples="<<360ULL*grid.size()<<'\n';
    cost.print("shoreline_update");
    memory();
}

// Bounded local survey with a closed embankment and a lower gate.
// Re-evaluate only the cells reached by the new water level.
void polder() {
    auto grid=Lattice::rectangle(1024,1024);
    std::vector<Elevation> surface(grid.size(),-60);
    std::vector<Sill> gates;
    for (U32 y=0;y<grid.height();++y) {
        gates.push_back({grid.index(299,y),grid.index(300,y),y==512?31:100});
        for (U32 x=300;x<grid.width();++x)
            surface[grid.index(x,y)]=static_cast<Elevation>((x*17+y*13)%90)-20;
    }
    surface[grid.index(300,512)]=-20;
    const std::array<CellIndex,1> ocean{0};
    Stopwatch build;
    FloodMap local(grid,surface,ocean,gates);
    const auto ms=build.ms();
    require(local.connected(30).size()==300*1024,"leak at wall");
    require(local.wet(grid.index(300,512),31),"sill blocked");
    require(local.connected(90).size()==grid.size(),"isolated flatland");
    Stopwatch over;
    U64 touched=0;
    for (auto i:local.changes(30,90)) touched+=i;
    const auto elapsed=over.ms();
    std::cout<<"patch="<<grid.size()<<" barriers="<<gates.size()<<" build_ms="<<ms
             <<" overtopped_count="<<local.changes(30,90).size()<<" sum_id="<<touched
             <<" iteration_ms="<<elapsed<<'\n';
}
}
int main(int argc,char** argv) try {
    river_check();
    global(static_cast<std::uint8_t>(argc>1?number(argv[1],5,10):8),argc>2?number(argv[2],1,16):4);
    polder();
    std::cout<<"result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
