#pragma once

#include <meridian/routes.hpp>
#include <vector>

namespace meridian::detail {

// A small set of explicitly mutable links. Distances between their endpoints
// are measured in the remaining graph. The overlay may use several of the
// links in a single query, in either order and with separate access rules.
class Overlay {
public:
    static constexpr std::size_t limit = 16;
    void configure(std::span<const LinkId> ids, std::span<const Link> links);
    [[nodiscard]] bool excludes(LinkId link) const noexcept {
        return !mask_.empty() && mask_[link] != 0;
    }
    void rebuild(std::uint32_t n, std::span<const Link> links, RouteProfile profile);
    void refresh(std::span<const Link> links, RouteProfile profile);
    Hop resolve(NodeId start, NodeId target, Hop base) const noexcept;

private:
    struct Portal {
        LinkId id;
        NodeId tail, head;
        std::uint64_t cost;
        std::vector<Hop> to_tail;
        std::vector<std::uint64_t> from_head;
    };
    std::vector<Portal> portals_;
    std::vector<std::uint8_t> mask_;
    std::vector<std::uint64_t> middle_;
};

} // namespace meridian::detail
