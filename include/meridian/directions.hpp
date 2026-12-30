#pragma once
#include <meridian/routes.hpp>
#include <meridian/executor.hpp>
#include <optional>
#include <utility>

namespace meridian {
namespace detail { struct DirectionData; }

// A read-only first-link table for one access/capacity profile on a
// frozen graph. A copy shares its storage. Unrelated graphs with exactly
// the same numbered endpoints can attach it and edit independently.
class DirectionTable {
public:
    // Deduplicates destinations. The graph must remain unchanged until
    // this call returns. The cap includes retained array payloads, not
    // temporary per-worker search storage. Nullopt indicates the bound
    // would be exceeded. Invalid inputs throw before dispatch.
    [[nodiscard]] static std::optional<DirectionTable> build(
        const Routes& graph,std::span<const NodeId> destinations,Executor& pool,
        RouteProfile profile={},std::uint64_t max_bytes=64ull<<20);

    [[nodiscard]] RouteProfile profile() const noexcept;
    [[nodiscard]] std::uint32_t nodes() const noexcept;
    [[nodiscard]] std::uint32_t destinations() const noexcept;
    [[nodiscard]] std::uint64_t payload_bytes() const noexcept;
    // For the ORIGINAL graph. Nullopt means no such row or endpoint.
    // no_link means already at destination or no route exists.
    [[nodiscard]] std::optional<LinkId> lookup(NodeId from,NodeId to) const noexcept;
private:
    friend class Routes;
    explicit DirectionTable(std::shared_ptr<const detail::DirectionData> p):data_(std::move(p)) {}
    std::shared_ptr<const detail::DirectionData> data_;
};
} // namespace meridian
