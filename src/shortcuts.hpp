#pragma once

#include <meridian/routes.hpp>
#include <optional>
#include <vector>
#include <memory>

namespace meridian::detail {

// An optional elimination tree for queries whose destinations don't fit the
// reverse-tree cache. Build once per topology. Reweight without reordering.
class Shortcuts {
public:
    Shortcuts();
    ~Shortcuts();
    bool prepare(std::uint32_t nodes, std::span<const Link> links,
                 std::span<const RouteProfile> profiles, std::span<const LinkId> frequent,
                 RouteStats& stats);
    std::optional<Hop> query(std::uint32_t nodes, std::span<const Link> links,
                            NodeId start, NodeId dest, RouteProfile profile, RouteStats& stats);
    bool prepare_hubs(std::span<const Link> links,std::uint64_t max_bytes,RouteStats& stats);
    void invalidate(LinkId id,Passage before,Passage after,RouteStats& stats);
    bool initiated() const noexcept { return attempted_; }
private:
    struct Data;
    std::unique_ptr<Data> data_;
    bool attempted_{};
};
} // namespace meridian::detail
