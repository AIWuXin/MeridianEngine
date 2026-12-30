#pragma once
#include "district_sites.hpp"
#include <meridian/corridor_graph.hpp>
#include <meridian/executor.hpp>
#include <meridian/transit.hpp>
#include <memory>
#include <utility>
#include <vector>

namespace lab::geo {
using namespace meridian;
using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr auto count=DistrictSites::capacity;
constexpr std::uint8_t depth=9;
using Stops=std::vector<CellIndex>;

// A coarse mixed-travel fixture. Sea cells have an explicit navigation
// cost. The separate land-only profile treats wet cells as impassable.
struct Atlas {
    Lattice grid=Lattice::globe(depth);
    std::vector<std::uint8_t> water;
    std::unique_ptr<CorridorGraph> graph;
    std::vector<Link> links;
    U32 terminals{},seams{},same_cell{},coastal{};
    U64 signature=0;
    double address_ms{},sample_ms{},field_ms{},trace_ms{};
    explicit Atlas(Executor& pool) {
        Stopwatch watch;
        const auto& sites=district_sites();
        Stops stops;
        stops.reserve(count);
        for (auto p:sites.centers) stops.push_back(grid.index(Cell::locate(p,depth)));
        address_ms=watch.ms();
        Stopwatch prepare;
        std::vector<TravelCell> terrain_grid(grid.size());
        water.resize(grid.size());
        pool.run(grid.size(),4096,[&](U32,Range r) {
            for (U32 i=r.begin;i<r.end;++i) {
                const auto material=terrain::sample(grid.cell(i).sample());
                water[i]=material<7;
                terrain_grid[i].effort=material<7?10u:material>11?7u:material>9?4u:2u;
            }
        });
        for (U32 i=0;i<sites.primary_sites+2;++i) {
            auto& terminal=terrain_grid[stops[i]].terminal;
            if (!terminal) { terminal=true; ++terminals; }
        }
        sample_ms=prepare.ms();
        Stopwatch spread;
        AccessMap access(grid,std::move(terrain_grid));
        field_ms=spread.ms();
        Stopwatch build;
        graph=std::make_unique<CorridorGraph>(access,stops);
        links.reserve(graph->segments().size()*2);
        for (U32 i=0;i<graph->segments().size();++i) {
            auto s=graph->segments()[i];
            auto trace=graph->trace(i);
            bool ship=false;
            for (auto step:trace) {
                ship|=water[step.cell]!=0;
                signature=mix64(signature+step.cell+mix64(step.cost));
            }
            same_cell+=!s.cost;
            coastal+=ship;
            seams+=grid.cell(trace.front().cell).face!=grid.cell(trace.back().cell).face;
            // Travel times are accelerated stress data, not estimates of
            // real days at walking speed. Preserve a positive local approach.
            const auto duration=1+static_cast<U32>((s.cost+15)/16);
            const Passage rule{duration,s.kind==SegmentKind::crossing?6u:4u};
            links.push_back({s.from,s.to,rule});
            links.push_back({s.to,s.from,rule});
            signature=mix64(signature+mix64((U64{s.from}<<32)+s.to)+duration);
        }
        trace_ms=build.ms();
    }
    void report() const {
        std::cout<<"world_routes level="<<unsigned(depth)<<" samples="<<grid.size()
                 <<" stops="<<count<<" hubs="<<terminals<<" segments="<<links.size()/2
                 <<" traces="<<graph->samples()<<" same_cell="<<same_cell
                 <<" crossing_faces="<<seams<<" with_water="<<coastal<<" signature="<<signature
                 <<" geometry_bytes="<<graph->storage_bytes()<<" addresses_ms="<<address_ms
                 <<" material_ms="<<sample_ms<<" field_ms="<<field_ms<<" expand_ms="<<trace_ms
                 <<std::endl;
    }
    Vec point(LinkId id,double t) const {
        const auto& sites=district_sites().centers;
        const auto& link=links.at(id);
        const auto a=sites[link.from],b=sites[link.to];
        if (t<=0.) return a;
        if (t>=1.) return b;
        const auto walk=graph->trace(id/2);
        if (walk.size()==1) return unit(a*(1.-t)+b*t);
        auto position=graph->position(id/2,id%2?1.-t:t);
        auto sample=[&](CellIndex c) {
            if (c==graph->stops()[link.from]) return a;
            if (c==graph->stops()[link.to]) return b;
            return grid.cell(c).sample();
        };
        auto x=sample(position.a),y=sample(position.b);
        return unit(x*(1.-position.fraction)+y*position.fraction);
    }
};
// Shared read-only geometry. The first large simulation prepares it on its
// own worker. No field generation, routing or timing depends on the camera.
inline std::shared_ptr<const Atlas> atlas() {
    static const auto data=[]() {
        Executor pool(4);
        return std::make_shared<const Atlas>(pool);
    }();
    return data;
}
} // namespace lab::geo
