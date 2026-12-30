#pragma once
#include "visit_trial.hpp"
#include "villages.hpp"
#include <tuple>

namespace lab::visits {
// Fixture buildings are only one source of demand. Pick one stable door
// per house on an adjacent public cell. The fallback is for coastal sites
// whose generated houses have no reachable door.
inline Trial open(Village& site) {
    if (!site.paths) site.update_access();
    const auto grid=site.local_grid();
    const auto costs=site.paths->cells();
    const auto labels=site.paths->labels();
    std::vector<CellIndex> doors;
    for (const auto& part:site.parts) if (part.dwelling) {
        const auto& plot=site.plan.find(part.slot)->plot;
        CellIndex best=no_cell;
        auto key=[&](CellIndex i) {
            return std::tuple{!labels[i].reachable(),costs[i].terminal,
                costs[i].effort,labels[i].cost,i};
        };
        auto consider=[&](int x,int y) {
            const auto i=site.address(plot.x+x,plot.y+y);
            if (costs[i].effort && (best==no_cell || key(i)<key(best))) best=i;
        };
        const auto w=static_cast<int>(plot.width),h=static_cast<int>(plot.height);
        for (int x=0;x<w;++x) {consider(x,-1);consider(x,h);}
        for (int y=0;y<h;++y) {consider(-1,y);consider(w,y);}
        if (best!=no_cell) doors.push_back(best);
    }
    if (doors.empty()) {
        for (const auto& part:site.parts) if (part.ground && doors.size()<8) {
            const auto& p=site.plan.find(part.slot)->plot;
            doors.push_back(site.address(p.x,p.y));
        }
    }
    if (doors.empty()) doors.push_back(site.address(0,0));
    return {grid,costs,std::move(doors)};
}

struct Suggestion {
    std::optional<SiteEdit> edit;
    Outcome original{},result{};
    U32 tested{};
};
// Bound the number of simulated alternatives. Use potential distance
// savings to shortlist spaced, vacant 2x2 plots. Rank those by actual
// completions and person-time. No search for a global optimum is implied.
inline Suggestion suggest(const Village& site,const Trial& trial) {
    U32 slot=Village::added;
    while (slot<Village::slots && site.plan.find(slot)) ++slot;
    if (slot==Village::slots) return {};
    const auto labels=trial.plan.flow.field().labels();
    const auto cells=trial.plan.flow.field().cells();
    const auto span=static_cast<int>(trial.grid.width());
    struct Candidate {U64 value; int x,y;};
    std::vector<Candidate> sites;
    const int edge=site.extent+7;
    for (int y=-edge;y<=edge;++y) for (int x=-edge;x<=edge;++x) {
        auto free=[&](int a,int b) {
            return !site.plan.grid().owner(a,b) && cells[site.address(a,b)].effort;
        };
        if (!free(x,y) || !free(x+1,y) || !free(x,y+1) || !free(x+1,y+1)) continue;
        U64 value=0;
        for (auto door:trial.demand.doors) {
            const auto i=static_cast<int>(door);
            const auto dx=i%span-site.margin()-x,dy=i/span-site.margin()-y;
            const auto nearest=[](int a){return std::min(std::abs(a),std::abs(a-1));};
            const auto cost=static_cast<U64>(nearest(dx)+nearest(dy));
            const auto bound=std::min<U64>(labels[door].cost,2*span);
            if (bound>cost) value+=bound-cost;
        }
        sites.push_back({value,x,y});
    }
    std::stable_sort(sites.begin(),sites.end(),[](auto a,auto b){return a.value>b.value;});
    Suggestion best;
    Field field(cells.begin(),cells.end());
    best.original=best.result=trial.score(field);
    std::vector<Candidate> tried;
    for (auto s:sites) {
        if (std::any_of(tried.begin(),tried.end(),[&](auto p){
            return std::abs(p.x-s.x)+std::abs(p.y-s.y)<4;
        })) continue;
        const SiteEdit edit{std::nullopt,SiteRecord{{slot,s.x,s.y,2,2,0},Village::fountain}};
        if (!site.preview(edit).accepted()) continue;
        tried.push_back(s);
        field.assign(cells.begin(),cells.end());
        for (int y=0;y<2;++y) for (int x=0;x<2;++x)
            field[site.address(s.x+x,s.y+y)]={1,true};
        auto result=trial.score(field);
        if (result<best.result) {best.edit=edit; best.result=result;}
        if (++best.tested==12) break;
    }
    return best;
}
} // namespace lab::visits
