#include "overlay.hpp"
#include <algorithm>
#include <functional>
#include <queue>
#include <stdexcept>
#include <utility>

namespace meridian::detail {
namespace {
using Cost = std::uint64_t;
constexpr Cost inf = UINT64_MAX;
Cost plus(Cost a, Cost b) noexcept { return a < inf - b ? a+b : inf; }
Cost cost(const Passage& p, RouteProfile profile) noexcept {
    return p.capacity>=profile.units && (p.access & profile.access) ? Cost{p.ticks}+p.penalty : inf;
}
}
void Overlay::configure(std::span<const LinkId> ids, std::span<const Link> links) {
    if (ids.size() > limit) throw std::invalid_argument("too many overlay links");
    if (!ids.empty()) mask_.assign(links.size(),0);
    for (auto id : ids) {
        if (id >= links.size() || mask_[id]) throw std::invalid_argument("invalid overlay link");
        mask_[id] = 1;
        portals_.push_back({id,links[id].from,links[id].to,inf,{},{}});
    }
    middle_.resize(ids.size()*ids.size());
}

void Overlay::rebuild(std::uint32_t n, std::span<const Link> links, RouteProfile profile) {
    if (portals_.empty()) return;
    std::vector<std::vector<LinkId>> forward(n), reverse(n);
    for (LinkId id = 0; id < links.size(); ++id) {
        auto& e = links[id];
        if (excludes(id) || cost(e.passage,profile) == inf) continue;
        forward[e.from].push_back(id);
        reverse[e.to].push_back(id);
    }
    using Entry = std::pair<Cost,NodeId>;
    std::priority_queue<Entry,std::vector<Entry>,std::greater<>> queue;
    for (auto& p : portals_) {
        p.from_head.assign(n,inf);
        p.to_tail.assign(n,Hop{});
        p.from_head[p.head] = 0;
        queue.emplace(0,p.head);
        while (!queue.empty()) {
            auto [d,u] = queue.top();
            queue.pop();
            if (d != p.from_head[u]) continue;
            for (auto id : forward[u]) {
                const auto& l = links[id];
                const auto alt = d + cost(l.passage,profile);
                if (alt < p.from_head[l.to]) {
                    p.from_head[l.to] = alt;
                    queue.emplace(alt,l.to);
                }
            }
        }
        p.to_tail[p.tail] = {no_link,0};
        queue.emplace(0,p.tail);
        while (!queue.empty()) {
            auto [d,u] = queue.top();
            queue.pop();
            if (d != p.to_tail[u].cost) continue;
            for (auto id : reverse[u]) {
                const auto& l = links[id];
                const auto alt = d + cost(l.passage,profile);
                auto& hop = p.to_tail[l.from];
                if (alt < hop.cost) {
                    hop = {id,alt};
                    queue.emplace(alt,l.from);
                } else if (alt == hop.cost && id < hop.via) {
                    hop.via = id;
                }
            }
        }
    }
}

void Overlay::refresh(std::span<const Link> links, RouteProfile profile) {
    const auto n = portals_.size();
    for (auto& p : portals_) p.cost = cost(links[p.id].passage,profile);
    // State i means "immediately after traversing link i". Floyd-Warshall
    // runs only on this tiny graph. Positive weights prohibit useful cycles.
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j)
            middle_[i*n+j] = i == j ? 0 :
                plus(portals_[i].from_head[portals_[j].tail],portals_[j].cost);
    for (std::size_t k = 0; k < n; ++k)
        for (std::size_t i = 0; i < n; ++i)
            for (std::size_t j = 0; j < n; ++j)
                middle_[i*n+j] = std::min(middle_[i*n+j],
                    plus(middle_[i*n+k],middle_[k*n+j]));
}

Hop Overlay::resolve(NodeId start, NodeId target, Hop best) const noexcept {
    const auto n = portals_.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto& p = portals_[i];
        const auto prefix = p.to_tail[start];
        const auto entry = plus(prefix.cost,p.cost);
        if (entry == inf || entry > best.cost) continue;
        const LinkId via = start == p.tail ? p.id : prefix.via;
        for (std::size_t j = 0; j < n; ++j) {
            const auto total = plus(entry,plus(middle_[i*n+j],portals_[j].from_head[target]));
            if (total < best.cost || (total != inf && total == best.cost && via < best.via))
                best = {via,total};
        }
    }
    return best;
}
} // namespace meridian::detail
