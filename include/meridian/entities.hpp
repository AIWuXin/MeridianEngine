#pragma once
#include <meridian/archive.hpp>
#include <meridian/membership.hpp>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace meridian {

// A nonzero, stable domain names one logical table in a world. Use a
// different domain for every independent table. A snapshot shares the
// domain of its source. Use the persistent serial for history, never a slot.
struct Entity {
    std::uint32_t domain{};
    Handle handle{};
    bool operator==(const Entity&) const=default;
};
struct Identity {
    std::uint32_t domain{};
    std::uint64_t serial{};
    bool operator==(const Identity&) const=default;
};
struct EntityRow {
    Entity entity;
    Identity id;
    std::uint32_t kind;
    GroupId group;
    bool operator==(const EntityRow&) const=default;
};
struct Spawn { std::uint32_t kind; GroupId group; };
struct TransferGroup { Entity entity; GroupId from,to; };
struct ComponentEdit {
    Entity entity;
    std::uint32_t type;
    std::optional<std::int64_t> value; // nullopt removes the component.
};
struct RelationEdit {
    Entity from,to;
    std::uint32_t type;
    bool present=true;
};
struct Neighbour {
    std::uint32_t type;
    Entity entity;
    bool operator==(const Neighbour&) const=default;
};
struct EntityBatch {
    std::span<const Spawn> spawn{};
    std::span<const Entity> retire{};
    std::span<const TransferGroup> move{};
    std::span<const ComponentEdit> components{};
    std::span<const RelationEdit> relations{};
};
struct EntityChanges {
    std::vector<Entity> created;
    std::uint32_t reused_slots{};
    std::uint64_t removed_relations{};
};
struct EntityStorage {
    std::uint32_t pages{},serial_pages{};
    std::uint64_t components{},relations{},relation_bytes{}; // Both directions, vector capacity.
};
struct EntityLimits {
    std::uint32_t extent=32'000'000,groups=1'000'000;
    std::uint64_t components=64'000'000,relations=64'000'000;
};

namespace detail { struct EntityState; }

// Copying this view pins a complete version, including reverse indices.
// Slots iterate in ascending order. Invalid handles never resolve.
class EntityView {
    friend class Entities;
    std::shared_ptr<const detail::EntityState> p_;
    explicit EntityView(std::shared_ptr<const detail::EntityState> state):p_(std::move(state)) {}
public:
    [[nodiscard]] std::uint32_t domain() const noexcept;
    [[nodiscard]] std::uint64_t revision() const noexcept;
    [[nodiscard]] std::uint32_t size() const noexcept;
    [[nodiscard]] std::uint32_t extent() const noexcept;
    [[nodiscard]] bool contains(Entity key) const noexcept;
    [[nodiscard]] Entity at(std::uint32_t slot) const noexcept; // {} for a hole.
    [[nodiscard]] Entity find(Identity id) const noexcept;
    [[nodiscard]] std::optional<EntityRow> row(Entity key) const;
    [[nodiscard]] std::optional<std::int64_t> component(Entity key,std::uint32_t type) const;
    // Filter zero means all types. Sorted by type, then peer slot.
    [[nodiscard]] std::vector<Neighbour> outgoing(Entity key,std::uint32_t type=0) const;
    [[nodiscard]] std::vector<Neighbour> incoming(Entity key,std::uint32_t type=0) const;
    [[nodiscard]] const Membership& membership() const & noexcept;
    const Membership& membership() const &&=delete;
    [[nodiscard]] EntityStorage storage() const;
    template<class Visitor> void each(Visitor visit) const {
        for (std::uint32_t i=0;i<extent();++i) {
            const auto e=at(i);
            if (e.domain) visit(*row(e));
        }
    }
    void write(ArchiveWriter& out,std::uint32_t& tag) const;
};

// Single writer. All handles in an edit refer to the input version.
// Retirements are sorted by slot before reuse. Spawns take serials in
// input order. Component and relation edits are set operations: identical
// duplicates coalesce. Conflicts, self links, zero types, invalid handles
// and edits targeting retiring entities reject the entire batch (nullopt).
// Retirement removes all components and incident edges in the same commit.
// As in PagedTable, erasing generation UINT32_MAX leaves an unreusable
// zero tombstone. It survives a write/read and never becomes generation 1.
class Entities {
    EntityView current_;
    explicit Entities(EntityView view):current_(std::move(view)) {}
public:
    Entities(std::uint32_t domain,std::uint32_t groups);
    [[nodiscard]] EntityView freeze() const noexcept {return current_;}
    [[nodiscard]] std::optional<EntityChanges> apply(const EntityBatch& batch);
    [[nodiscard]] static Entities read(ArchiveReader& in,std::uint32_t& tag,EntityLimits limits={});
};
} // namespace meridian
