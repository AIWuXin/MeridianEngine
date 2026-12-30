#pragma once

#include <meridian/transit.hpp>

namespace meridian::detail {

// Shared semantic check at the restore boundary. A caller also checks id
// uniqueness, or an entire interval for RangeTransit. No route depends on
// the id within an otherwise identical run.
inline bool valid_journey(Routes& graph,Tick now,const Journey& j) {
    const auto& r=j.request;
    if (r.origin>=graph.nodes() || r.destination>=graph.nodes() ||
        !r.access || !r.units || j.node >= graph.nodes() ||
        j.start > j.ready || j.ready > now ||
        (j.ready == now && (j.hops || j.stage != Stage::pending)) ||
        (j.hops && (j.node == j.request.destination ||
                   j.request.origin == j.request.destination)) ||
        (!j.hops && (j.node != j.request.origin || j.ready != j.start))) return false;
    const auto check_link = [&] {
        return j.link < graph.links().size() && graph.links()[j.link].from == j.node &&
               graph.links()[j.link].to != j.node;
    };
    // An earlier hop may have been edited since entry. Its duration
    // still lies in [1, UINT32_MAX]. Avoid overflow on long histories.
    const auto plausible = [](Tick hops,Tick elapsed) {
        return hops <= elapsed && (hops > UINT64_MAX/UINT32_MAX || elapsed <= hops*UINT32_MAX);
    };
    if (j.stage == Stage::moving) {
        return check_link() && j.node != j.request.destination && j.hops &&
            (j.hops != 1 || (j.node == j.request.origin && j.ready == j.start)) &&
            j.ready <= j.entered && j.entered < now &&
            now <= j.due && j.due - j.entered <= UINT32_MAX &&
            j.waited >= j.entered - j.ready &&
            j.waited <= j.entered - j.start && plausible(j.hops-1,j.entered-j.start-j.waited);
    }
    if (j.entered || j.due || j.waited > j.ready - j.start ||
        !plausible(j.hops,j.ready-j.start-j.waited)) return false;
    if (j.stage == Stage::queued) {
        return check_link() && j.node != j.request.destination &&
            graph.links()[j.link].passage.capacity>=r.units &&
            (graph.links()[j.link].passage.access & r.access);
    }
    if (j.link != no_link) return false;
    if (j.stage == Stage::blocked) {
        return !graph.next(j.node, j.request.destination, j.request.access, j.request.units).reachable();
    }
    return j.stage == Stage::pending;
}
} // namespace meridian::detail
