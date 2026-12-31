#pragma once
#include <meridian/codec.hpp>

namespace meridian {
// A connected service area may span several application-defined partitions.
// Independent areas can be separate networks. Node ids and the link ids in
// admissions are stable. Even a retired road cannot be rebound to new ends.
using RoadId=std::uint64_t;
struct Road { RoadId id; Link link; };
enum class RoadAction : std::uint8_t { add, passage, remove };
struct RoadEdit {
    std::uint64_t revision; // Compare against the version that was previewed.
    RoadAction action;
    RoadId id;
    Link link{}; // passage verifies both endpoints. remove uses id only.
};
enum class RoadError : std::uint8_t { none, stale, missing, duplicate, invalid, exhausted };
enum class RoadFallback : std::uint8_t { none, adjacency_rebuild, all_origins };
struct RoadResult {
    RoadError error{};
    RoadFallback fallback{};
    std::uint32_t origins{},partitions{};
    std::uint64_t replanned{},invalidated_entries{},elapsed_ns{};
    [[nodiscard]] bool accepted() const noexcept {return error==RoadError::none;}
};

// Static-cost routes (no timetable). Calls happen at a complete boundary,
// before departures. New ids must exceed the previous maximum. Removing
// closes a link permanently, keeping a slot for occupants and historical
// admissions. Any journey that already entered retains its exit tick.
// Waiting trips at potentially affected origins replan on the next step,
// retaining priority and age. Latest routes also drive service-area queries.
class RoadNetwork {
    struct Tag {RoadId id; bool retired;};
    std::vector<std::uint32_t> partition_;
    std::vector<Tag> ids_;
    Transit trips_;
    std::uint64_t revision_{};
    RoadNetwork(std::vector<std::uint32_t>,Transit,std::vector<Tag>,std::uint64_t);
    [[nodiscard]] LinkId index(RoadId id) const noexcept;
public:
    RoadNetwork(std::vector<std::uint32_t> partitions,std::span<const Road> roads);
    [[nodiscard]] std::uint64_t revision() const noexcept {return revision_;}
    [[nodiscard]] const Transit& traffic() const noexcept {return trips_;}
    // Borrow until the next edit. Preserve a RoadId across edits.
    [[nodiscard]] const Link* find(RoadId id) const noexcept;
    [[nodiscard]] RoadId key(LinkId link) const;
    [[nodiscard]] RoadId last_id() const noexcept;
    [[nodiscard]] RoadError preview(const RoadEdit& edit) const noexcept;
    [[nodiscard]] RoadResult apply(const RoadEdit& edit);
    [[nodiscard]] Hop route(NodeId from,NodeId to,RouteProfile profile={}) {
        return trips_.route(from,to,profile);
    }
    [[nodiscard]] bool submit(Request request) {return trips_.submit(request);}
    [[nodiscard]] std::span<const Arrival> step(std::vector<Admission>* admissions=nullptr) {
        return trips_.step(UINT32_MAX,admissions);
    }
    void write(ArchiveWriter& out,std::uint32_t& tag) const;
    [[nodiscard]] static RoadNetwork read(ArchiveReader& in,std::uint32_t& tag,TransitLimits limits={});
};
} // namespace meridian
