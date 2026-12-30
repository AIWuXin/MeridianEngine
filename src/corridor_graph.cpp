#include <meridian/corridor_graph.hpp>
#include <algorithm>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace meridian::planet {
using U64=std::uint64_t;

CorridorGraph::CorridorGraph(const AccessMap& map,std::span<const CellIndex> stops,
                             U64 max_samples):grid_(map.grid()) {
    if (stops.size()>no_stop) throw std::length_error("too many stops");
    const auto labels=map.labels();
    const auto cells=map.cells();
    std::unordered_map<CellIndex,StopId> owner;
    for (StopId i=0;i<stops.size();++i) {
        const auto c=stops[i];
        if (c>=grid_.size()) throw std::out_of_range("stop outside lattice");
        if (labels[c].terminal==c) owner.try_emplace(c,i);
    }
    for (CellIndex c=0;c<grid_.size();++c)
        if (labels[c].terminal==c && !owner.contains(c))
            throw std::invalid_argument("terminal has no stop");
    stops_.assign(stops.begin(),stops.end());
    hubs_.assign(stops.size(),no_stop);
    std::vector<Corridor> corridors;
    map.corridors(corridors);
    std::vector<CellIndex> walk;
    offsets_.push_back(0);
    auto append=[&](Segment edge) {
        if (walk.size()>max_samples-points_.size()) throw std::length_error("trace sample budget");
        if (walk.empty() || walk.front()!=stops[edge.from] || walk.back()!=stops[edge.to])
            throw std::logic_error("broken corridor endpoints");
        U64 cost=0;
        CellIndex previous=walk.front();
        for (auto c:walk) {
            if (c!=previous) cost+=(U64{cells[previous].effort}+cells[c].effort+1)/2;
            points_.push_back({c,cost});
            previous=c;
        }
        if (cost!=edge.cost) throw std::logic_error("incorrect corridor cost");
        segments_.push_back(edge);
        offsets_.push_back(points_.size());
    };
    for (auto c:corridors) {
        if (!map.path(c,walk)) throw std::logic_error("missing corridor trace");
        append({owner.at(c.a),owner.at(c.b),SegmentKind::crossing,c.cost});
    }
    for (StopId i=0;i<stops.size();++i) {
        const auto label=labels[stops[i]];
        if (!label.reachable()) continue;
        const auto hub=owner.at(label.terminal);
        hubs_[i]=hub;
        if (hub==i) continue;
        if (!map.path(stops[i],walk)) throw std::logic_error("missing feeder trace");
        append({i,hub,SegmentKind::feeder,label.cost});
    }
}

std::span<const Waypoint> CorridorGraph::trace(std::size_t id) const {
    if (id>=segments_.size()) throw std::out_of_range("unknown segment");
    return std::span<const Waypoint>(points_).subspan(offsets_[id],offsets_[id+1]-offsets_[id]);
}

SegmentPosition CorridorGraph::position(std::size_t id,double t) const {
    if (!(t>=0. && t<=1.)) throw std::invalid_argument("progress outside segment");
    const auto steps=trace(id);
    if (!t || steps.size()==1) return {steps.front().cell,steps.front().cell,0.};
    const auto desired=t*static_cast<double>(steps.back().cost);
    if (t==1. || desired>=static_cast<double>(steps.back().cost))
        return {steps.back().cell,steps.back().cell,0.};
    auto b=std::upper_bound(steps.begin(),steps.end(),desired,[](double cost,Waypoint w) {
        return cost<static_cast<double>(w.cost);
    });
    const auto& a=*(b-1);
    const auto ratio=(desired-static_cast<double>(a.cost))/static_cast<double>(b->cost-a.cost);
    return {a.cell,b->cell,std::clamp(ratio,0.,1.)};
}

U64 CorridorGraph::storage_bytes() const noexcept {
    return stops_.capacity()*sizeof(CellIndex)+hubs_.capacity()*sizeof(StopId)+
        segments_.capacity()*sizeof(Segment)+offsets_.capacity()*sizeof(std::size_t)+
        points_.capacity()*sizeof(Waypoint);
}
CorridorCatalog::CorridorCatalog(std::vector<Layer> layers,U64 max_references)
    :graphs_(std::move(layers)) {
    if (graphs_.empty() || graphs_.size()>64 || !graphs_.front())
        throw std::invalid_argument("invalid corridor layer count");
    const auto& base=*graphs_.front();
    const auto grid=base.grid();
    U64 remaining=max_references;
    for (const auto& graph:graphs_) {
        if (!graph || graph->grid().spherical()!=grid.spherical() ||
            graph->grid().width()!=grid.width() || graph->grid().height()!=grid.height() ||
            !std::ranges::equal(graph->stops(),base.stops()))
            throw std::invalid_argument("different corridor addressing");
        if (graph->segments().size()>remaining || graph->segments().size()>UINT32_MAX)
            throw std::length_error("corridor reference budget");
        remaining-=graph->segments().size();
    }
    using U32=std::uint32_t;
    std::unordered_multimap<U64,U32> seen;
    seen.reserve(base.segments().size());
    ids_.resize(graphs_.size());
    for (U32 k=0;k<graphs_.size();++k) {
        const auto& graph=*graphs_[k];
        auto& list=ids_[k];
        list.reserve(graph.segments().size());
        for (U32 i=0;i<graph.segments().size();++i) {
            const auto edge=graph.segments()[i];
            const U64 key=(U64{edge.from}<<32)|edge.to;
            auto [first,last]=seen.equal_range(key);
            U32 id=UINT32_MAX;
            for (auto at=first;at!=last;++at) {
                const auto j=at->second;
                if (entries_[j].segment==edge && std::ranges::equal(trace(j),graph.trace(i))) {
                    id=j;
                    break;
                }
            }
            if (id==UINT32_MAX) {
                if (entries_.size()==UINT32_MAX) throw std::length_error("too many corridor ids");
                id=static_cast<U32>(entries_.size());
                entries_.push_back({edge,0});
                sources_.push_back({k,i});
                seen.emplace(key,id);
            }
            entries_[id].layers|=U64{1}<<k;
            list.push_back(id);
        }
    }
}
std::span<const Waypoint> CorridorCatalog::trace(std::size_t id) const {
    const auto ref=sources_.at(id);
    return graphs_[ref.layer]->trace(ref.local);
}
SegmentPosition CorridorCatalog::position(std::size_t id,double t) const {
    const auto ref=sources_.at(id);
    return graphs_[ref.layer]->position(ref.local,t);
}
U64 CorridorCatalog::storage_bytes() const noexcept {
    U64 n=graphs_.capacity()*sizeof(Layer)+entries_.capacity()*sizeof(CatalogEntry)+
        sources_.capacity()*sizeof(Reference)+ids_.capacity()*sizeof(ids_.front());
    for (const auto& list:ids_) n+=list.capacity()*sizeof(std::uint32_t);
    return n;
}

} // namespace meridian::planet
