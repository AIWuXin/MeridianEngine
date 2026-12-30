#include "check.hpp"
#include "../labs/streets.hpp"
#include <cstdio>
#include <numeric>
int main() {
    using namespace lab::city;
    District site;
    Streets roads(site.view);
    roads.report();
    CHECK(roads.homes.size()+roads.isolated_homes==site.places.homes.size());
    CHECK(roads.isolated_homes==0 && roads.isolated_sites==0);
    CHECK(roads.graph().links().size()<roads.original);
    for (auto& r:roads.homes) {
        auto& p=site.plan.find(r.plot)->plot;
        auto point=location(r.cell);
        CHECK((point.x==p.x-1 || point.x==p.x+int(p.width))?
            point.y>=p.y && point.y<p.y+int(p.height):
            point.x>=p.x && point.x<p.x+int(p.width) &&
            (point.y==p.y-1 || point.y==p.y+int(p.height)));
    }
    lab::Stopwatch t;
    Routes graph(roads.graph().nodes(),roads.copy());
    const bool ready=graph.prepare_shortcuts(UINT32_MAX,std::span{roads.bridge}.first(2));
    std::cout<<"index="<<ready<<" setup_ms="<<t.ms()<<" arcs="<<graph.stats().shortcut_arcs
        <<" triangles="<<graph.stats().triangles<<" labels="<<graph.stats().label_capacity<<std::endl;
    t={};
    const bool built=graph.prepare_hubs();
    std::cout<<"hub_ready="<<built<<" build_ms="<<t.ms()<<" hub_count="<<graph.stats().hub_entries
        <<" hub_bytes="<<graph.stats().hub_bytes<<std::endl;
    CHECK(built);
    auto& goal=roads.work.front();
    for (auto& dwelling:roads.homes) CHECK(graph.next(dwelling.node,goal.node).reachable());
    for (auto& d:roads.work) CHECK(graph.next(d.node,goal.node).reachable());
    for (auto& d:roads.wells) CHECK(graph.next(d.node,goal.node).reachable());
    // Check hub answers against the original cell graph. Keep tie order
    // identical, with both ends of each bridge pinned in the compact graph.
    Streets raw(site.view,Streets::Width::regular,true);
    Routes full(raw.graph().nodes(),raw.copy());
    CHECK(raw.original==raw.graph().links().size());
    for (U32 stage=0;stage<2;++stage) {
        if (stage) {
            for (U32 i=0;i<2;++i) {
                graph.change(roads.bridge[i],{4,0});
                full.change(raw.bridge[i],{1,0});
            }
        }
        for (U32 j=0;j<6;++j) {
            const auto target=j*83;
            for (auto& h:roads.homes) {
                auto a=full.next(raw.graph().compact(h.cell),raw.work[target].node);
                auto b=graph.next(h.node,roads.work[target].node);
                CHECK(a.reachable() && a.cost==b.cost);
                if (a.via==no_link) CHECK(b.via==no_link);
                else CHECK(raw.graph().trace(a.via).front().link==roads.graph().trace(b.via).front().link);
            }
        }
        CHECK(graph.stats().hub_profiles==1);
    }
}
