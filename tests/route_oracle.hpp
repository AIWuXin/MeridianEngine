#pragma once
#include "check.hpp"
#include <meridian/routes.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <vector>

using namespace meridian;
using U32 = std::uint32_t;
using Cost = std::uint64_t;

// Deliberately independent O(V^3) oracle. For a fixed destination, compare
// both the cost and first edge after every online topology/cost edit.
inline void compare(Routes& g, U32 mask, U32 dests, U32 units=1) {
    const auto n = g.nodes();
    std::vector<Cost> costs(n * n, UINT64_MAX);
    auto at = [&](NodeId i, NodeId j) -> Cost& { return costs[i * n + j]; };
    for (NodeId i = 0; i < n; ++i) at(i, i) = 0;
    for (auto [a,b,p] : g.links()) {
        if ((p.access & mask) && p.capacity>=units)
            at(a,b) = std::min(at(a,b), Cost{p.ticks} + p.penalty);
    }
    for (NodeId k = 0; k < n; ++k)
        for (NodeId i = 0; i < n; ++i)
            for (NodeId j = 0; j < n; ++j)
                if (at(i,k) != UINT64_MAX && at(k,j) != UINT64_MAX)
                    at(i,j) = std::min(at(i,j), at(i,k) + at(k,j));
    for (NodeId d = 0; d < dests; ++d) {
        for (NodeId i = 0; i < n; ++i) {
            const auto hop = g.next(i, d, mask, units);
            CHECK(hop.cost == at(i,d));
            LinkId best = no_link;
            for (LinkId id = 0; id < g.links().size(); ++id) {
                const auto [a,b,p] = g.links()[id];
                if (a == i && (p.access & mask) && p.capacity>=units &&
                        at(b,d) != UINT64_MAX && at(b,d) + p.ticks + p.penalty == at(i,d)) {
                    best = id;
                    break;
                }
            }
            CHECK(hop.via == best);
            CHECK(g.first_link(i,d,mask,units)==best);
        }
    }
}
