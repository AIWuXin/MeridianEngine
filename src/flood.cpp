#include <meridian/flood.hpp>
#include <algorithm>
#include <functional>
#include <queue>
#include <stdexcept>
#include <utility>

namespace meridian::planet {
namespace {
using Node=CellIndex;
using Heights=std::array<Elevation,4>;

// Store one four-edge override only at touched vertices. Empty barriers
// need no extra grid. No unordered iteration can affect a traversal.
class Crests {
    struct Item { Node from; unsigned side; Elevation height; };
    std::vector<Node> index_;
    std::vector<Heights> data_;
public:
    Crests(Lattice grid,std::span<const Sill> barriers) {
        if (barriers.empty()) return;
        std::vector<Item> items;
        auto add=[&](Node a,Node b,Elevation h) {
            if (a>=grid.size() || b>=grid.size())
                throw std::invalid_argument("invalid sill endpoint");
            auto adj=grid.neighbors(a);
            auto found=std::find(adj.begin(),adj.end(),b);
            if (found==adj.end()) throw std::invalid_argument("sill is not an edge");
            items.push_back({a,static_cast<unsigned>(found-adj.begin()),h});
        };
        for (auto [a,b,h]:barriers) {
            add(a,b,h);
            add(b,a,h);
        }
        std::sort(items.begin(),items.end(),[](auto a,auto b){
            return a.from!=b.from?a.from<b.from:a.side<b.side;
        });
        index_.assign(grid.size(),no_cell);
        unsigned previous=4;
        for (const auto& e:items) {
            if (index_[e.from]==no_cell) {
                index_[e.from]=static_cast<Node>(data_.size());
                data_.emplace_back().fill(INT32_MIN);
            } else if (previous==e.side) {
                throw std::invalid_argument("duplicate edge crest");
            }
            data_.back()[e.side]=e.height;
            previous=e.side;
        }
    }
    const Heights* at(Node i) const noexcept {
        return index_.empty() || index_[i]==no_cell?nullptr:&data_[index_[i]];
    }
};
} // namespace

FloodMap::FloodMap(Lattice grid,std::span<const Elevation> ground,
                   std::span<const CellIndex> outlets,std::span<const Sill> barriers)
    : grid_(grid) {
    if (ground.size()!=grid.size()) throw std::invalid_argument("wrong elevation dimensions");
    Crests edges(grid,barriers);
    level_.assign(grid.size(),sealed);
    next_.assign(grid.size(),no_cell);
    order_.reserve(grid.size());
    using Candidate=std::pair<Elevation,Node>;
    std::priority_queue<Candidate,std::vector<Candidate>,std::greater<>> frontier;
    for (auto o:outlets) {
        if (o>=grid.size() || ground[o]==sealed)
            throw std::invalid_argument("invalid outlet");
        if (next_[o]!=no_cell) continue;
        level_[o]=ground[o];
        next_[o]=o;
        frontier.emplace(ground[o],o);
    }

    // Minimax Dijkstra. Samples reached below the current spill surface
    // are final immediately. Drain their connected plateau via a FIFO,
    // avoiding a heap operation for every sample of a sheltered basin.
    std::vector<Node> plateau;
    while (!frontier.empty()) {
        const auto [surface,seed]=frontier.top();
        frontier.pop();
        if (surface!=level_[seed]) continue;
        plateau.clear();
        plateau.push_back(seed);
        for (std::size_t k=0;k<plateau.size();++k) {
            const Node at=plateau[k];
            order_.push_back(at);
            const auto adjacent=grid.neighbors(at);
            const auto* sill=edges.at(at);
            for (unsigned side=0;side<4;++side) {
                const Node i=adjacent[side];
                if (i==no_cell || level_[i]<=surface) continue;
                auto next=std::max(surface,ground[i]);
                if (sill) next=std::max(next,(*sill)[side]);
                if (next>=level_[i]) continue;
                level_[i]=next;
                next_[i]=at;
                if (next==surface) plateau.push_back(i);
                else frontier.emplace(next,i);
            }
        }
    }
}
bool FloodMap::wet(CellIndex i,Elevation surface) const {
    const auto crest=level_.at(i);
    return crest!=sealed && crest<=surface;
}
std::span<const CellIndex> FloodMap::connected(Elevation surface) const {
    const auto last=std::upper_bound(order_.begin(),order_.end(),surface,
        [&](Elevation h,CellIndex i){return h<level_[i];});
    return std::span<const CellIndex>{order_}.first(static_cast<std::size_t>(last-order_.begin()));
}
std::span<const CellIndex> FloodMap::changes(Elevation before,Elevation after) const {
    const auto lo=connected(std::min(before,after)).size();
    return connected(std::max(before,after)).subspan(lo);
}
std::vector<std::uint64_t> FloodMap::accumulate(std::span<const std::uint64_t> weights) const {
    if (weights.size()!=grid_.size()) throw std::invalid_argument("wrong accumulation dimensions");
    std::vector<std::uint64_t> result(weights.begin(),weights.end());
    for (auto it=order_.rbegin();it!=order_.rend();++it) {
        const auto i=*it,j=next_[i];
        if (i==j) continue;
        if (result[j]>UINT64_MAX-result[i]) throw std::overflow_error("catchment sum overflow");
        result[j]+=result[i];
    }
    return result;
}
std::uint64_t FloodMap::storage_bytes() const noexcept {
    return sizeof(Elevation)*level_.capacity()+sizeof(CellIndex)*(next_.capacity()+order_.capacity());
}
} // namespace meridian::planet
