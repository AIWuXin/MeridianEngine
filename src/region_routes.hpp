#pragma once

#include <meridian/routes.hpp>
#include <optional>

namespace meridian::detail {
class RegionRoutes {
    struct Index;
    std::unique_ptr<Index> index_;
public:
    RegionRoutes() noexcept;
    ~RegionRoutes();
    [[nodiscard]] bool active() const noexcept {return index_!=nullptr;}
    [[nodiscard]] RegionStats stats() const noexcept;
    bool prepare(const Routes& graph,std::span<const NodeId> sizes,
                 std::span<const RouteProfile> profiles,RegionOptions options,Executor* workers);
    std::optional<Hop> query(const Routes& graph,NodeId from,NodeId dest,RouteProfile profile);
    void invalidate(const Link& edge,Passage next) noexcept;
};
} // namespace meridian::detail
