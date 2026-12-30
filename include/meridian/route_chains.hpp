#pragma once

#include <meridian/routes.hpp>

namespace meridian {
inline constexpr NodeId no_node=UINT32_MAX;

// Times inside a contracted link are relative to admission. Penalties
// affect path cost but never move a traveler forward along the trace.
struct ChainStep {
    LinkId link;
    NodeId from,to;             // Original graph ids.
    std::uint32_t begin,end;    // Physical time in [begin,end).
    bool operator==(const ChainStep&) const=default;
};
struct ChainPosition {
    LinkId link;
    NodeId from,to;
    double fraction;
    std::uint32_t duration;  // Original link time, in ticks.
};

// Immutable contraction of unbranched runs in an ordinary directed graph.
// Pass every possible origin, destination and intermediate decision point
// in stops. Other isolated nodes disappear. Each retained source node has a
// compact id assigned in increasing source order. Compact links are ordered
// by their first original link, preserving the engine's shortest-path ties.
//
// For a static graph and trips between retained nodes, costs, access and
// capacities are preserved. Each direction of a chain has constant capacity
// and access. The whole chain is one commitment for live Transit. Pin both
// ends of timetable, mutable or independently observed links. A finite cap
// also bounds the uninterrupted cost; every input edge must fit it.
class RouteChains {
public:
    RouteChains(std::uint32_t nodes,std::span<const Link> links,
                std::span<const NodeId> stops={},std::uint32_t max_cost=UINT32_MAX);
    [[nodiscard]] std::uint32_t nodes() const noexcept {return static_cast<NodeId>(sources_.size());}
    [[nodiscard]] std::span<const NodeId> original_nodes() const noexcept {return sources_;}
    // no_node for a contracted or unpinned isolated vertex.
    [[nodiscard]] NodeId compact(NodeId original) const {return compact_.at(original);}
    [[nodiscard]] std::span<const Link> links() const noexcept {return links_;}
    [[nodiscard]] LinkId chain_of(LinkId original) const {return owner_.at(original);}
    [[nodiscard]] std::span<const ChainStep> trace(LinkId chain) const;
    // Elapsed must lie in [0, passage.ticks]. Exact internal boundaries
    // select the next link. The final endpoint has fraction one.
    [[nodiscard]] ChainPosition position(LinkId chain,double elapsed) const;
    [[nodiscard]] std::uint64_t storage_bytes() const noexcept;
private:
    std::vector<NodeId> compact_,sources_;
    std::vector<Link> links_;
    std::vector<LinkId> owner_,offsets_;
    std::vector<ChainStep> steps_;
};
} // namespace meridian
