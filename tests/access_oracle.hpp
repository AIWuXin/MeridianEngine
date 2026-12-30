#pragma once
#include <meridian/access.hpp>
#include <tuple>
#include <vector>

namespace access_test {
using namespace meridian::planet;
using U64=std::uint64_t;
using Cells=std::vector<TravelCell>;
using Ids=std::vector<CellIndex>;
using Answers=std::vector<Access>;

inline U64 link_cost(TravelCell a,TravelCell b) {
    return (U64{a.effort}+b.effort+1)/2;
}
// Independent synchronous relaxation to convergence. No priority queue
// or dynamic repair from the production implementation.
inline Answers oracle(Lattice grid,const Cells& cells) {
    Answers known(grid.size());
    for (CellIndex i=0;i<grid.size();++i)
        if (cells[i].terminal && cells[i].effort) known[i]={0,i,i};
    for (CellIndex pass=0;pass<grid.size();++pass) {
        auto next=known;
        for (CellIndex i=0;i<grid.size();++i) if (cells[i].effort) {
            for (auto j:grid.neighbors(i)) if (j!=no_cell && known[j].reachable()) {
                const auto cost=known[j].cost+link_cost(cells[i],cells[j]);
                auto& result=next[i];
                if (std::tie(cost,known[j].terminal,j)<std::tie(result.cost,result.terminal,result.next))
                    result={cost,known[j].terminal,j};
            }
        }
        if (known==next) break;
        known.swap(next);
    }
    return known;
}
} // namespace access_test
