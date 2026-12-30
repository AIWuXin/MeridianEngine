#include <meridian/directions.hpp>
#include <meridian/transit.hpp>
#include <array>
#include <iostream>

int main() {
    using namespace meridian;
    Executor workers(2);
    const std::array<NodeId,1> targets{3};
    const std::vector<Link> edges{{0,1,{2,2}},{1,3,{1,2}},{0,2,{2,2}},{2,3,{4,2}}};
    Routes planning(4,edges);
    auto open=DirectionTable::build(planning,targets,workers);
    planning.change(0,{2,0});
    auto closed=DirectionTable::build(planning,targets,workers);
    if (!open || !closed) return 1;
    const std::array plans{*open,*closed};
    Transit west(4,edges),east(4,edges);
    if (!west.set_directions(plans) || !east.set_directions(plans)) return 2;

    // Same numbered road layout, independent passage edits and clocks.
    east.change(0,{2,0});
    if (!west.submit({7,0,3}) || !east.submit({7,0,3})) return 3;
    if (!west.step().empty() || !east.step().empty()) return 4;
    const auto* a=west.find(7);
    const auto* b=east.find(7);
    if (!a || !b || a->link!=0 || b->link!=2) return 4;
    // This price was not anticipated. Fall back until a plan fits again.
    east.change(3,{4,2,UINT32_MAX,50});
    if (east.network().stats().active_tables || west.network().stats().active_tables!=1) return 5;
    east.change(3,edges[3].passage);
    if (east.network().stats().active_tables!=1) return 6;
    for (auto* line:{&west,&east}) {
        if (!line->skip_to(2) || !line->step().empty()) return 7;
        if (line->network().stats().direction_queries!=2) return 8;
        if (!line->skip_to(line->next_action())) return 9;
        const auto done=line->step();
        if (done.size()!=1 || done[0].finish!=(line==&west?3u:6u)) return 10;
        std::cout<<done[0].id<<" arrived "<<done[0].finish<<'\n';
    }
}
