#include <meridian/route_chains.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace meridian {
namespace {
using U32=std::uint32_t;
struct Ends {
    std::array<LinkId,2> in{},out{};
    unsigned char incoming{},outgoing{};
    bool keep{};
    void enter(LinkId i) noexcept {
        if (incoming<2) in[incoming++]=i;
        else keep=true;
    }
    void leave(LinkId i) noexcept {
        if (outgoing<2) out[outgoing++]=i;
        else keep=true;
    }
};

// Every interior maps incoming to outgoing links bijectively. A U-turn
// costs strictly more than staying at the previous retained vertex.
bool through(const Ends& e,NodeId here,std::span<const Link> links,
             std::span<LinkId> next) noexcept {
    if (e.keep || !e.incoming || e.incoming!=e.outgoing) return false;
    auto compatible=[&](LinkId incoming,LinkId outgoing) {
        const auto& a=links[incoming];
        const auto& b=links[outgoing];
        return a.from!=here && b.to!=here && a.from!=b.to &&
            a.passage.access==b.passage.access && a.passage.capacity==b.passage.capacity;
    };
    if (e.incoming==1) {
        if (!compatible(e.in[0],e.out[0])) return false;
        next[e.in[0]]=e.out[0];
        return true;
    }
    const auto a=links[e.in[0]].from,b=links[e.in[1]].from;
    if (a==b) return false;
    auto forward=e.out[0],reverse=e.out[1];
    if (links[forward].to==a) std::swap(forward,reverse);
    if (links[forward].to!=b || links[reverse].to!=a ||
        !compatible(e.in[0],forward) || !compatible(e.in[1],reverse)) return false;
    next[e.in[0]]=forward;
    next[e.in[1]]=reverse;
    return true;
}
} // namespace

RouteChains::RouteChains(NodeId n,std::span<const Link> edges,std::span<const NodeId> stops,
                         U32 limit) {
    if (!n || edges.size()>no_link || !limit)
        throw std::invalid_argument("invalid route contraction dimensions");
    std::vector<Ends> ends(n);
    for (const auto stop:stops) ends.at(stop).keep=true;
    for (LinkId i=0;i<edges.size();++i) {
        auto [u,v,p]=edges[i];
        if (u>=n || v>=n) throw std::out_of_range("chain endpoint");
        if (!p.ticks || p.ticks>limit || p.penalty>limit-p.ticks)
            throw std::invalid_argument("chain input cost");
        ends[u].leave(i);
        ends[v].enter(i);
    }
    std::vector<LinkId> next(edges.size(),no_link);
    for (NodeId u=0;u<n;++u) {
        auto& e=ends[u];
        if (e.incoming || e.outgoing) e.keep=!through(e,u,edges,next);
    }
    // Walk each directed run once, without recursion. An extra retained
    // point found on the reverse run can only shorten an earlier chain.
    // Use the original ends here: inserted cuts never alter next[].
    std::vector<unsigned char> seen(edges.size());
    auto visit=[&](LinkId edge) {
        U32 sum=0;
        for (auto i=edge;i!=no_link && !seen[i];i=next[i]) {
            seen[i]=1;
            const auto& e=edges[i];
            const auto cost=e.passage.ticks+e.passage.penalty;
            if (sum>limit-cost) {
                ends[e.from].keep=true;
                sum=0;
            }
            sum+=cost;
        }
    };
    for (LinkId i=0;i<edges.size();++i)
        if (ends[edges[i].from].keep && !seen[i]) visit(i);
    // Components with no junction have no initial seed. Give a one-way
    // ring (or both directions of a two-way ring) a stable smallest node.
    for (LinkId i=0;i<edges.size();++i) if (!seen[i]) {
        auto first=i;
        for (auto k=next[i];k!=i;k=next[k]) {
            if (k==no_link || seen[k]) throw std::logic_error("incomplete chain");
            if (edges[k].from<edges[first].from) first=k;
        }
        ends[edges[first].from].keep=true;
        visit(first);
    }

    compact_.assign(n,no_node);
    for (NodeId u=0;u<n;++u) if (ends[u].keep) {
        compact_[u]=nodes();
        sources_.push_back(u);
    }
    owner_.resize(edges.size(),no_link);
    steps_.reserve(edges.size());
    offsets_.push_back(0);
    for (LinkId i=0;i<edges.size();++i) {
        const auto& first=edges[i];
        if (!ends[first.from].keep) continue;
        auto chain=static_cast<LinkId>(links_.size());
        Passage p{0,first.passage.capacity,first.passage.access,0};
        for (auto k=i;;k=next[k]) {
            const auto& e=edges[k];
            const auto start=p.ticks;
            p.ticks+=e.passage.ticks;
            p.penalty+=e.passage.penalty;
            steps_.push_back({k,e.from,e.to,start,p.ticks});
            owner_[k]=chain;
            if (ends[e.to].keep) {
                links_.push_back({compact_[first.from],compact_[e.to],p});
                offsets_.push_back(static_cast<LinkId>(steps_.size()));
                break;
            }
        }
    }
    if (steps_.size()!=edges.size()) throw std::logic_error("lost chain edge");
}

std::span<const ChainStep> RouteChains::trace(LinkId id) const {
    if (id>=links_.size()) throw std::out_of_range("route chain");
    return {steps_.data()+offsets_[id],offsets_[id+1]-offsets_[id]};
}
ChainPosition RouteChains::position(LinkId id,double t) const {
    const auto path=trace(id);
    if (!(t>=0 && t<=path.back().end)) throw std::invalid_argument("chain elapsed time");
    const auto& step=*std::upper_bound(path.begin(),path.end()-1,t,
        [](double elapsed,const ChainStep& s){return elapsed<s.end;});
    return {step.link,step.from,step.to,(t-step.begin)/(step.end-step.begin),step.end-step.begin};
}
std::uint64_t RouteChains::storage_bytes() const noexcept {
    return (compact_.capacity()+sources_.capacity())*sizeof(NodeId)+
        (owner_.capacity()+offsets_.capacity())*sizeof(LinkId)+links_.capacity()*sizeof(Link)+
        steps_.capacity()*sizeof(ChainStep);
}
} // namespace meridian
