#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <optional>
#include <vector>

namespace meridian::pixels {

// One byte per texel, 16 colors in each material palette and 255 for air.
// Colors are RGBA in memory (least significant byte = red).
constexpr std::uint8_t clear = 255;
constexpr std::uint32_t rgba(std::uint32_t rgb, std::uint8_t alpha = 255) noexcept {
    return ((rgb & 255) << 16) | (rgb & 0xff00) | ((rgb >> 16) & 255)
        | (std::uint32_t{alpha} << 24);
}
using Palette = std::array<std::uint32_t,16>;
struct Rect { std::uint32_t x,y,width,height; };
struct Region {
    Rect texels;
    float pivot_x, pivot_y; // Native pixels measured from the top left.
};
struct Order {
    std::uint32_t layer;
    std::int32_t depth;
    std::uint64_t id;        // Stable tie break for equal depths.
};
struct Sprite {
    Region region;
    Order order;
    float x, y;
    float scale_x = 1, scale_y = 1;
    std::uint32_t palette = 0;
    float opacity = 1;
    bool snap = true;
    std::uint32_t token = 0;  // Nonzero for selectable objects. CPU only.
};
enum class MipFilter { single, blend };
// When weight>0, mix with the next half-size rectangle, rounded up in
// each dimension. Blend premultiplied colors once, in the same quad.
struct MipBlend {
    std::uint16_t x{},y{};
    float weight{};
};
struct Instance {
    float x,y,width,height;
    Rect texels;
    std::uint32_t palette;
    float opacity;
    MipBlend mip{};
};

struct AtlasView {
    std::uint32_t width,height;
    std::span<const std::uint8_t> indices;
    std::span<const Palette> palettes;
};
struct Hit {
    std::uint32_t token;
    Order order;
    Instance bounds;
    float alpha;
};

// Attenuate only sprites strictly in front of 'after' inside a circular
// window. All distances are in screen pixels. Quantizing the falloff in
// square cells preserves the native pixel grid. Ordinary batches have
// no per-instance cutaway fields.
struct Cutaway {
    Order after;
    float x,y,inner,outer;
    float cell=1,minimum=0;
    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] bool covers(Order order) const noexcept;
    // Relative opacity at a screen pixel center. Requires a valid mask.
    [[nodiscard]] float opacity(float px,float py) const noexcept;
};
struct CutawayPass {
    std::span<const Instance> instances;
    std::uint32_t first; // First affected slot in sorted order.
    Cutaway mask;
};

class MipAtlas;
class Batch {
public:
    void begin(std::uint32_t width, std::uint32_t height);
    void reserve(std::size_t instances);
    // Returns false for culled sprites. Emit separate slices when an object
    // spans several occlusion planes (ground, bridge, figures, canopy).
    bool add(const Sprite& sprite);
    // Same screen extent and anchor as add(sprite). Select a smaller
    // rectangle from atlas for the renderer and CPU picking together.
    // Blend keeps the original extent. Native and upscaled sprites
    // always use their original, unfiltered texels.
    bool add(const Sprite& sprite,const MipAtlas& atlas,MipFilter filter=MipFilter::single);
    [[nodiscard]] std::span<const Instance> finish();
    // One depth split, no copy of the submitted texture data. Subsequent
    // pick() calls use the same cutaway until begin, add or plain finish.
    [[nodiscard]] CutawayPass finish(Cutaway mask);
    // Topmost selectable texel at the center of this screen pixel. Uses
    // snapped rectangles, palette alpha and the same filtering as sprite_ps.
    // Decorations with token zero are transparent to selection.
    [[nodiscard]] std::optional<Hit> pick(std::uint32_t x,std::uint32_t y,
                                         AtlasView atlas,float threshold=.15f) const;
    [[nodiscard]] std::size_t submitted() const noexcept { return submitted_; }
    [[nodiscard]] std::size_t visible() const noexcept { return items_.size(); }
private:
    struct Item { Order order; std::uint32_t slot,token; };
    std::vector<Item> items_;
    std::vector<Instance> instances_, sorted_;
    std::vector<std::uint32_t> offsets_;
    std::vector<std::uint64_t> order_keys_, scratch_;
    std::optional<Cutaway> cutaway_;
    bool packed_order();
    bool reordered_{};
    std::uint32_t width_{}, height_{};
    std::size_t submitted_{};
};

} // namespace meridian::pixels
