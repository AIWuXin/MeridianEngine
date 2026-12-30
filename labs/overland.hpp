#pragma once
#include "metrics.hpp"
#include "terrain.hpp"
#include <meridian/access.hpp>
#include <meridian/executor.hpp>
#include <meridian/flood.hpp>
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <numeric>
#include <optional>

namespace lab::overland {
using namespace meridian;
using namespace meridian::planet;
using U64=std::uint64_t;
using U32=std::uint32_t;
using Ids=std::vector<CellIndex>;
using Links=std::vector<Corridor>;
constexpr U64 seed=87291;
constexpr Elevation low=-90,high=90;

struct Terrain {
    Lattice grid;
    std::uint8_t level;
    std::vector<Elevation> bed;
    Ids sites;
    std::vector<NodeId> node;
    std::optional<FloodMap> ocean;
    std::optional<AccessMap> network;
    Elevation surface=low;
    double generation_ms{},flood_ms{},prepare_ms{},access_ms{};

    explicit Terrain(std::uint8_t depth,U32 count,U32 lanes)
        :grid(Lattice::globe(depth)),level(depth),bed(grid.size()),node(grid.size(),no_cell) {
        require(!count || (count>=2 && count<=grid.size()),"invalid site count");
        Executor pool(lanes);
        Stopwatch generate;
        pool.run(grid.size(),4096,[&](U32,Range range) {
            for (U32 i=range.begin;i<range.end;++i) {
                auto v=grid.cell(i).sample();
                const auto x=v.x*terrain::radius,y=v.y*terrain::radius;
                const auto r=std::sqrt(x*x+y*y);
                auto h=terrain::height(v,x,y,r);
                if (v.z>0 && r<860.) {
                    const auto type=terrain::sample(v);
                    if (type<7 && h>=0) h=-.02;
                    if (type>=7 && h<0) h=.06;
                }
                bed[i]=static_cast<Elevation>(std::lround(h*30000));
            }
        });
        generation_ms=generate.ms();
        Stopwatch flood;
        const auto sink=static_cast<CellIndex>(std::min_element(bed.begin(),bed.end())-bed.begin());
        ocean.emplace(grid,bed,std::array{sink});
        flood_ms=flood.ms();
        if (!count) return; // A host may attach its own real terminal ids.
        Stopwatch prepare;
        // Synthetic centers occupy distinct cells above the highest stage.
        // The headless stress test uses a dispersed distribution of stops.
        std::vector<CellIndex> dry;
        for (CellIndex i=0;i<grid.size();++i)
            if (bed[i]>high && bed[i]<13500) dry.push_back(i);
        require(dry.size()>=count,"insufficient high ground");
        auto choose=[](CellIndex i,CellIndex j) {
            const auto a=mix64(seed+i),b=mix64(seed+j);
            return a==b?i<j:a<b;
        };
        if (count<dry.size()) std::nth_element(dry.begin(),dry.begin()+count,dry.end(),choose);
        sites.assign(dry.begin(),dry.begin()+count);
        std::sort(sites.begin(),sites.end());
        for (U32 i=0;i<sites.size();++i) node[sites[i]]=i;
        std::vector<TravelCell> cells(grid.size());
        for (CellIndex i=0;i<grid.size();++i) cells[i]=travel(i,surface);
        prepare_ms=prepare.ms();
        Stopwatch build;
        network.emplace(grid,std::move(cells));
        access_ms=build.ms();
    }
    TravelCell travel(CellIndex i,Elevation z) const {
        // Inland lakes below the reference shore remain obstacles. Exposed
        // tidal flats can carry a route. Costs are integer stress data.
        const bool lake=bed[i]<=0 && ocean->threshold(i)>high;
        const auto rough=static_cast<U32>(std::max(0,bed[i]))/2200;
        const auto effort=lake || ocean->wet(i,z)?0u:1+rough+static_cast<U32>(mix64(i)%3);
        return {effort,node[i]!=no_cell};
    }
    std::size_t adjust(Elevation goal) {
        require(goal>=low && goal<=high,"stage out of range");
        auto change=ocean->changes(surface,goal);
        std::vector<TravelEdit> edits;
        edits.reserve(change.size());
        for (auto i:change) edits.push_back({i,travel(i,surface),travel(i,goal)});
        require(network->apply(edits),"failed shoreline transaction");
        surface=goal;
        return edits.size();
    }
    void compare_full() const {
        std::vector<TravelCell> cells(grid.size());
        for (CellIndex i=0;i<grid.size();++i) cells[i]=travel(i,surface);
        AccessMap reference(grid,std::move(cells));
        require(std::ranges::equal(reference.labels(),network->labels()) &&
                std::ranges::equal(reference.cells(),network->cells()),"field repair divergence");
    }
    U64 check_walk(const Ids& route) const {
        U64 sum=0;
        auto cells=network->cells();
        for (std::size_t k=1;k<route.size();++k) {
            const auto a=route[k-1],b=route[k];
            auto adj=grid.neighbors(a);
            require(std::find(adj.begin(),adj.end(),b)!=adj.end(),"teleport in overland path");
            require(cells[a].effort && cells[b].effort,"walk crossed forbidden land");
            sum+=(U64{cells[a].effort}+cells[b].effort+1)/2;
        }
        return sum;
    }
    std::vector<Link> graph(const Links& corridors) const {
        std::vector<Link> links;
        links.reserve(2*corridors.size());
        for (auto c:corridors) {
            auto a=node[c.a],b=node[c.b];
            require(a!=no_cell && b!=no_cell && a<b && c.cost && c.cost<=UINT32_MAX,
                "invalid overland passage");
            Passage rule{static_cast<U32>(c.cost),4};
            links.push_back({a,b,rule});
            links.push_back({b,a,rule});
        }
        return links;
    }
    bool path(Routes& router,const Links& corridors,NodeId a,NodeId b,Ids& route) const {
        route.clear();
        auto first=router.next(a,b);
        if (!first.reachable()) return false;
        route.push_back(sites[a]);
        Ids section;
        for (U32 hops=0;a!=b;++hops) {
            require(hops<sites.size(),"cycle in overland route");
            auto link=router.first_link(a,b);
            require(link!=no_link && network->path(corridors.at(link/2),section),"stale corridor");
            if (link&1) std::reverse(section.begin(),section.end());
            require(section.front()==route.back(),"overland discontinuity");
            route.insert(route.end(),section.begin()+1,section.end());
            a=router.links()[link].to;
        }
        require(check_walk(route)==first.cost,"incorrect route time");
        return true;
    }
};

inline U64 audit(const Terrain& t,const Links& edges) {
    U64 digest=0,crossings=0,walked=0;
    Ids walk;
    for (auto c:edges) {
        require(t.network->path(c,walk) && t.check_walk(walk)==c.cost &&
            walk.front()==c.a && walk.back()==c.b,"bad corridor geometry");
        crossings+=t.grid.cell(c.a).face!=t.grid.cell(c.b).face;
        walked+=walk.size();
        digest=mix64(digest+c.a+mix64(c.b+c.cost)+c.x+c.y);
    }
    std::cout<<" audited_samples="<<walked<<" cross_face_links="<<crossings;
    return digest;
}
} // namespace lab::overland
