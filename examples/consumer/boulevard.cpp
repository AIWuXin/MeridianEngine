#include <meridian/grid_projection.hpp>
#include <meridian/publication.hpp>
#include <meridian/route_chains.hpp>
#include <meridian/site_plan.hpp>
#include <meridian/transit.hpp>
#include <array>
#include <iostream>
#include <vector>

// This host owns coordinates, building classes, clock rate and bridge policy.
// Only the installed Core and Planet libraries are needed.
namespace {
using namespace meridian;
using namespace meridian::planet;
struct Display {
    SiteView site;
    Tick tick;
    std::vector<std::pair<TripId,Point>> travelers;
};
constexpr std::array<Point,8> cells{{{29,0},{30,0},{31,0},{32,0},{33,0},{34,0},{31,1},{32,1}}};
}
int main() {
    const SiteRecord house{{17,29,-2,3,2},10},shop{{25,33,-2,2,2},11};
    SitePlan layout(200,{house,shop});
    const std::array<Link,8> road{{
        {0,1,{1,1}},{1,2,{1,1}},{2,3,{1,1}},{3,4,{1,1}},{4,5,{1,1}},
        {2,6,{1,1}},{6,7,{1,1}},{7,3,{1,1}}
    }};
    // Keep both doors plus the two ends of the mutable span.
    RouteChains map(8,road,std::array<NodeId,4>{0,2,3,5});
    if (map.nodes()!=4 || map.links().size()!=4 || map.trace(map.chain_of(5)).size()!=3) return 1;
    const auto bridge=map.chain_of(2);
    Transit traffic(map.nodes(),{map.links().begin(),map.links().end()});
    if (!traffic.prepare_routes(UINT32_MAX,std::array{bridge}) || !traffic.prepare_hubs()) return 2;
    for (auto id:{70002u,70001u}) if (!traffic.submit({id,map.compact(0),map.compact(5)})) return 3;
    Publication<Display> screen;
    std::vector<const Journey*> refs;
    auto publish=[&] {
        // Refs stay on the owner thread. The consumer pins geometry and
        // value copies, so later transport steps cannot change its image.
        traffic.journey_refs(refs);
        return screen.publish([&](Display& frame) {
            frame.site=layout.view();
            frame.tick=traffic.now();
            frame.travelers.clear();
            for (const auto* j:refs) {
                auto p=cells[map.original_nodes()[j->node]];
                if (j->stage==Stage::moving) {
                    auto sample=map.position(j->link,double(frame.tick-1-j->entered)+.5);
                    p=cells[sample.from]+(cells[sample.to]-cells[sample.from])*sample.fraction;
                }
                frame.travelers.emplace_back(j->request.id,p);
            }
        });
    };
    if (!traffic.step().empty() || !publish()) return 4;
    auto first=screen.latest();
    if (first->travelers.size()!=2 || first->travelers[0].first!=70001 ||
        first->travelers[0].second.x!=29.5 || first->travelers[1].second.x!=29.) return 5;
    auto moved=house;
    moved.plot.x=30;
    if (!layout.apply(std::array{SiteEdit{house,moved}}).accepted()) return 6;
    std::vector<Arrival> delivered;
    for (Tick tick=1;tick<=8;++tick) {
        if (tick==3) traffic.change(bridge,{1,0});
        for (auto a:traffic.step()) delivered.push_back(a);
        if (!publish()) return 7;
        if (tick==4) {
            auto read=screen.latest();
            if (read->travelers.back().second.y!=1.) return 8;
        }
    }
    auto last=screen.latest();
    if (delivered.size()!=2 || delivered[0].finish!=5 || delivered[1].finish!=8 ||
        delivered[1].waited!=1 || !last->travelers.empty()) return 9;
    if (first->site.at(32,-1) || last->site.at(32,-1)!=moved ||
        last->site.changes_from(first->site)!=std::vector{SiteEdit{house,moved}}) return 10;
    constexpr IsoGrid grid{4};
    const Frame origin({.2,.8,-.4});
    Camera camera(3100000,{1280,720},{},Frame(origin.surface(grid.offset({31,0}),3100000),origin.up()));
    for (double tile:{64.,32.,4.,.1}) {
        camera.set_zoom(grid.zoom_for(camera,tile));
        GridProjection project(camera,origin,grid);
        const auto window=project.window({{-64,-64},{64,64}},{128,128});
        std::vector<SiteRecord> visible;
        last->site.query({window.first.x,window.first.y,window.last.x,window.last.y},visible);
        if (visible.size()!=2 || !project.project(first->travelers.front().second).visible) return 11;
    }
    std::cout<<"arrivals=5,8 wait=1 sites=2 retained_frame="<<first->tick<<" current="<<last->tick<<"\n";
}
