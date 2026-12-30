#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace meridian::pixels {

struct Cluster {
    double x,y;                // First representative, never averaged.
    std::uint32_t key,count;
    bool operator==(const Cluster&) const = default;
};

// Ordered screen-space grouping for dense sprites or symbols. Supply the
// selected item first, then a stable application order. A candidate joins
// the nearest existing representative inside the open exclusion rectangle.
// The first submitted representative wins equal distances. The caller can
// record the returned index per member. No simulation state is modified.
class Clusters {
public:
    void reserve(std::uint32_t count);
    void begin(double spacing_x,double spacing_y);
    // Same semantics as begin. Supply the expected screen extent for
    // dense clouds. Outliers are accepted, switching to the general index
    // for the rest of the pass. A false return means the hint was too
    // large or empty. The pass still began successfully.
    bool begin_view(double spacing_x,double spacing_y,
                    std::uint32_t width,std::uint32_t height,double margin=0);
    [[nodiscard]] bool using_grid() const noexcept { return pitch_!=0; }
    [[nodiscard]] std::uint32_t add(double x,double y,std::uint32_t key);
    [[nodiscard]] std::span<const Cluster> groups() const noexcept { return groups_; }
    [[nodiscard]] std::uint32_t submitted() const noexcept { return count_; }
private:
    std::uint32_t bucket(std::int32_t x,std::int32_t y) const noexcept;
    struct Link { std::int32_t x,y; std::uint32_t next; };
    std::vector<Cluster> groups_;
    std::vector<Link> links_;
    std::vector<std::uint32_t> buckets_;
    std::vector<std::uint32_t> cells_;
    std::array<std::int32_t,9> offsets_{};
    std::int32_t pitch_{},rows_{},left_{},top_{};
    void fallback();
    double dx_{},dy_{};
    std::uint32_t count_{};
};
} // namespace meridian::pixels
