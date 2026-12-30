#pragma once

#include <meridian/transit.hpp>

namespace meridian::detail {

// Owns timetable data and caches. Adjacency follows a graph exchange.
// Invalidate and rebind the passage span after every actual graph edit.
class ScheduledRoutes {
public:
    ScheduledRoutes(const Routes& graph,Timetable data,std::uint32_t cache_limit);
    ~ScheduledRoutes();
    ScheduledRoutes(const ScheduledRoutes&)=delete;
    ScheduledRoutes& operator=(const ScheduledRoutes&)=delete;

    [[nodiscard]] const Timetable& table() const noexcept { return table_; }
    [[nodiscard]] bool timed() const noexcept { return table_.routing==ServiceRouting::earliest; }
    [[nodiscard]] ServiceStats stats() const noexcept;
    [[nodiscard]] bool open(LinkId id,Tick now) const noexcept;
    [[nodiscard]] std::optional<Tick> slot(LinkId id,Tick now,std::size_t skip) const noexcept;
    [[nodiscard]] Hop plan(NodeId from,NodeId to,Tick at,RouteProfile profile);
    void invalidate(const Routes& graph) noexcept;
private:
    struct Search;
    Timetable table_;
    std::vector<std::uint32_t> index_;
    std::unique_ptr<Search> search_;
};
} // namespace meridian::detail
