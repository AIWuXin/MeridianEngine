#include <meridian/road_network.hpp>
#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace meridian {
namespace {
using U=std::uint32_t;
using Clock=std::chrono::steady_clock;
bool valid(Link link,std::size_t count) {
    return link.from<count && link.to<count && link.from!=link.to && link.passage.ticks &&
           link.passage.penalty<=UINT32_MAX-link.passage.ticks;
}
std::vector<Link> extract(std::size_t n,std::span<const Road> roads) {
    if (!n || n>UINT32_MAX || roads.size()>no_link) throw std::invalid_argument("invalid road dimensions");
    std::vector<Link> result;
    result.reserve(roads.size());
    RoadId previous=0;
    for (auto r:roads) {
        if (r.id<=previous || !valid(r.link,n)) throw std::invalid_argument("bad road or unordered key");
        result.push_back(r.link);
        previous=r.id;
    }
    return result;
}
}
RoadNetwork::RoadNetwork(std::vector<U> partitions,std::span<const Road> roads)
    :partition_(std::move(partitions)),
     trips_(static_cast<U>(partition_.size()),extract(partition_.size(),roads)) {
    for (auto r:roads) ids_.push_back({r.id,false});
}
RoadNetwork::RoadNetwork(std::vector<U> partitions,Transit trips,std::vector<Tag> ids,std::uint64_t version)
    :partition_(std::move(partitions)),ids_(std::move(ids)),trips_(std::move(trips)),revision_(version) {}
LinkId RoadNetwork::index(RoadId id) const noexcept {
    auto it=std::lower_bound(ids_.begin(),ids_.end(),id,[](Tag item,RoadId target){return item.id<target;});
    return it!=ids_.end() && it->id==id && !it->retired ? static_cast<LinkId>(it-ids_.begin()):no_link;
}
const Link* RoadNetwork::find(RoadId id) const noexcept {
    const auto i=index(id);
    return i==no_link?nullptr:&trips_.network().links()[i];
}
RoadId RoadNetwork::key(LinkId i) const {return ids_.at(i).id;}
RoadId RoadNetwork::last_id() const noexcept {return ids_.empty()?0:ids_.back().id;}
RoadError RoadNetwork::preview(const RoadEdit& edit) const noexcept {
    if (edit.revision!=revision_) return RoadError::stale;
    if (revision_==UINT64_MAX) return RoadError::exhausted;
    if (!edit.id) return RoadError::invalid;
    if (edit.action==RoadAction::add) {
        if (ids_.size()==no_link) return RoadError::exhausted;
        if (edit.id<=last_id()) return RoadError::duplicate;
        return valid(edit.link,partition_.size())?RoadError::none:RoadError::invalid;
    }
    const auto* old=find(edit.id);
    if (!old) return RoadError::missing;
    if (edit.action==RoadAction::remove) return RoadError::none;
    return edit.action==RoadAction::passage && edit.link.from==old->from && edit.link.to==old->to &&
        valid(edit.link,partition_.size())?RoadError::none:RoadError::invalid;
}

RoadResult RoadNetwork::apply(const RoadEdit& edit) {
    const auto start=Clock::now();
    RoadResult result;
    result.error=preview(edit);
    if (!result.accepted()) return result;
    const bool append=edit.action==RoadAction::add;
    const auto id=append?static_cast<LinkId>(ids_.size()):index(edit.id);
    const auto& graph=trips_.network();
    const auto links=graph.links();
    const auto prev=graph.stats();
    Link link=edit.link;
    if (edit.action==RoadAction::remove) {
        link=links[id];
        link.passage.capacity=0;
    }
    // Every path newly using (or losing) this edge has a prefix reaching
    // its tail *without* using that edge. Include all such origins even
    // across partitions, ignoring access restrictions conservatively.
    std::vector<std::uint8_t> marked(graph.nodes());
    std::vector<U> queue{link.from},zones;
    marked[link.from]=1;
    const auto incoming=graph.incoming();
    for (std::size_t i=0;i<queue.size();++i) {
        zones.push_back(partition_[queue[i]]);
        for (auto edge:incoming.at(queue[i])) {
            const auto from=links[edge].from;
            if (!marked[from] && links[edge].passage.capacity) {
                marked[from]=1;
                queue.push_back(from);
            }
        }
    }
    std::sort(zones.begin(),zones.end());
    result.partitions=static_cast<U>(std::unique(zones.begin(),zones.end())-zones.begin());
    result.origins=static_cast<U>(queue.size());
    if (append) {
        // Append keeps all local ids. Rebuild only this service area's
        // adjacency. No scan, remap or rescheduling of moving trips.
        std::vector<Link> extended(links.begin(),links.end());
        extended.push_back(link);
        Transit fresh(graph.nodes(),std::move(extended));
        ids_.reserve(ids_.size()+1);
        result.invalidated_entries=(prev.builds-prev.evictions)*graph.nodes();
        result.replanned=trips_.revise(id,link.passage,&fresh,marked);
        ids_.push_back({edit.id,false});
        result.fallback=RoadFallback::adjacency_rebuild;
    } else {
        if (link!=links[id]) {
            result.replanned=trips_.revise(id,link.passage,nullptr,marked);
            result.invalidated_entries=graph.stats().invalidated_nodes-prev.invalidated_nodes;
            if (queue.size()==graph.nodes()) result.fallback=RoadFallback::all_origins;
        }
        if (edit.action==RoadAction::remove) ids_[id].retired=true;
    }
    ++revision_;
    result.elapsed_ns=static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count());
    return result;
}

void RoadNetwork::write(ArchiveWriter& out,U& tag) const {
    write_transit(out,tag++,trips_.snapshot());
    out.begin({tag++,1,8+4ULL*partition_.size()+9ULL*ids_.size()});
    out.integer(revision_);
    out.array<U>(partition_);
    for (const auto& item:ids_) {
        out.integer(item.id);
        out.integer<std::uint8_t>(item.retired?1:0);
    }
    out.end();
}
RoadNetwork RoadNetwork::read(ArchiveReader& in,U& tag,TransitLimits limits) {
    auto state=read_transit(in,tag++,limits);
    if (!state.nodes || state.timetable!=Timetable{} ||
        in.expect(tag++).bytes!=8+4ULL*state.nodes+9ULL*state.links.size())
        throw ArchiveError("invalid road dimensions");
    const auto revision=in.integer<std::uint64_t>();
    std::vector<U> zones(state.nodes);
    in.array<U>(zones);
    std::vector<Tag> ids;
    for (auto link:state.links) {
        const auto key=in.integer<RoadId>();
        const auto dead=in.integer<std::uint8_t>();
        if (!key || (!ids.empty() && ids.back().id>=key) || !valid(link,zones.size()) ||
            dead>1 || (dead && link.passage.capacity)) throw ArchiveError("invalid road tag");
        ids.push_back({key,dead!=0});
    }
    in.end();
    Transit restored(1,{});
    if (!restored.restore(std::move(state))) throw ArchiveError("invalid road traffic");
    return RoadNetwork(std::move(zones),std::move(restored),std::move(ids),revision);
}
} // namespace meridian
