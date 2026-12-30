#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace meridian {

// Handles belong to one table. Odd generations identify live slots. Generation
// zero is never issued, even if a hot slot would otherwise wrap around.
struct Handle {
    std::uint32_t slot{};
    std::uint32_t generation{};

    constexpr bool operator==(const Handle&) const noexcept = default;
    constexpr std::uint64_t value() const noexcept {
        return (std::uint64_t{generation} << 32) | slot;
    }
    static constexpr Handle from_value(std::uint64_t v) noexcept {
        return {static_cast<std::uint32_t>(v), static_cast<std::uint32_t>(v >> 32)};
    }
};

// Stable physical rows. No implicit compaction and no per-entity allocations.
// Column spans include holes. Never keep a span across structural edits.
template<class... Fields>
class Table {
    static_assert(sizeof...(Fields) != 0);
    static_assert(((std::is_trivially_copyable_v<Fields> &&
        std::is_nothrow_default_constructible_v<Fields> &&
        std::is_nothrow_copy_assignable_v<Fields> &&
        !std::is_same_v<Fields, bool>) && ...));

public:
    using Columns = std::tuple<std::vector<Fields>...>;
    struct Image {
        Columns columns;
        std::vector<std::uint32_t> generations;
        std::vector<std::uint32_t> free;
    };

    Table() = default;
    Table(const Table&) = default;
    Table(Table&& other) noexcept { swap(other); }
    Table& operator=(Table other) noexcept { swap(other); return *this; }

    [[nodiscard]] std::uint32_t extent() const noexcept {
        return static_cast<std::uint32_t>(image_.generations.size());
    }
    [[nodiscard]] std::uint32_t size() const noexcept { return live_; }
    [[nodiscard]] bool contains(Handle h) const noexcept {
        return (h.generation & 1u) && h.slot < extent()
            && image_.generations[h.slot] == h.generation;
    }
    [[nodiscard]] Handle handle_at(std::uint32_t slot) const noexcept {
        if (slot >= extent() || !(image_.generations[slot] & 1u)) return {};
        return {slot, image_.generations[slot]};
    }
    template<std::size_t I> auto column() noexcept {
        return std::span{std::get<I>(image_.columns)};
    }
    template<std::size_t I> auto column() const noexcept {
        return std::span{std::get<I>(image_.columns)};
    }
    void reserve(std::uint32_t capacity) {
        std::apply([=](auto&... cols) { (cols.reserve(capacity), ...); }, image_.columns);
        image_.generations.reserve(capacity);
    }

    // Append one contiguous run of default-initialized live slots. Returns
    // its first index. This intentionally does not reuse fragmented holes.
    std::uint32_t append(std::uint32_t count) {
        const auto first = extent();
        if (count > UINT32_MAX - first) throw std::length_error("slot limit");
        const auto end = first + count;
        if (end > capacity()) {
            const auto growth = std::uint64_t{first} + first / 2 + 16;
            reserve(std::max(end, static_cast<std::uint32_t>(
                std::min<std::uint64_t>(growth, UINT32_MAX))));
        }
        std::apply([=](auto&... cols) { (cols.resize(end), ...); }, image_.columns);
        image_.generations.resize(end, 1);
        live_ += count;
        return first;
    }
    [[nodiscard]] Handle create() {
        if (image_.free.empty()) return {append(1), 1};
        const auto slot = image_.free.back();
        image_.free.pop_back();
        ++live_;
        return {slot, ++image_.generations[slot]};
    }
    [[nodiscard]] bool erase(Handle h) {
        if (!contains(h)) return false;
        if (h.generation != UINT32_MAX) image_.free.push_back(h.slot);
        ++image_.generations[h.slot]; // UINT32_MAX -> 0, permanently retired.
        --live_;
        std::apply([&](auto&... cols) {
            ((cols[h.slot] = Fields{}), ...);
        }, image_.columns);
        return true;
    }
    [[nodiscard]] const Image& image() const noexcept { return image_; }

    // Validate the generation bitmap and the *order* of the free stack on
    // recovery. A rejected image leaves all handles in the current table valid.
    [[nodiscard]] bool restore(Image&& next) {
        const auto n = next.generations.size();
        if (n > UINT32_MAX || next.free.size() > n) return false;
        if (!std::apply([=](const auto&... cols) {
                return ((cols.size() == n) && ...);
            }, next.columns)) return false;
        std::uint32_t alive = 0;
        std::size_t reusable = 0;
        for (auto g : next.generations) {
            if (g & 1u) ++alive;
            else if (g != 0) ++reusable;
        }
        if (reusable != next.free.size()) return false;
        if (reusable) {
            std::vector<bool> seen(n);
            for (auto i : next.free) {
                if (i >= n || seen[i] || !next.generations[i] ||
                        (next.generations[i] & 1u)) return false;
                seen[i] = true;
            }
        }
        image_ = std::move(next);
        live_ = alive;
        return true;
    }

private:
    void swap(Table& other) noexcept {
        image_.columns.swap(other.image_.columns);
        image_.generations.swap(other.image_.generations);
        image_.free.swap(other.image_.free);
        std::swap(live_,other.live_);
    }
    std::size_t capacity() const noexcept {
        auto result = image_.generations.capacity();
        std::apply([&](const auto&... cols) {
            ((result = std::min(result, cols.capacity())), ...);
        }, image_.columns);
        return result;
    }
    Image image_;
    std::uint32_t live_{};
};

} // namespace meridian
