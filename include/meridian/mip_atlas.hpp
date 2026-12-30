#pragma once

#include <meridian/pixels.hpp>

namespace meridian::pixels {

struct MipSample {
    Rect texels;
    MipBlend mip{};
};

// Immutable indexed sprite atlas with reduced copies appended to new rows.
// Each reduction is made from the original rectangle, never its neighbors.
// Every output sample is either 255 or an ink present under that sample.
// The source palette chooses representative inks. Runtime recoloring can
// still swap palettes. Only 255 is a hole during generation.
class MipAtlas {
public:
    MipAtlas() = default;
    MipAtlas(AtlasView source, std::span<const Rect> regions,
             std::uint32_t palette = 0, std::uint32_t max_height = 16384);
    [[nodiscard]] AtlasView view(std::span<const Palette> palettes) const noexcept {
        return {width_,height_,indices_,palettes};
    }
    [[nodiscard]] std::size_t registered() const noexcept { return chains_.size(); }
    // Screen extents are in pixels. The original rectangle is retained
    // for unregistered sprites, native size and integer upscaling.
    [[nodiscard]] Rect select(Rect original,float width,float height) const noexcept;
    // Continuous transitions at 0.45 to 0.35 times the source extent,
    // then half those scales for each successive level. The larger of
    // the two relative scales controls selection. Zero weight means one
    // rectangle only. The result is independent of the preceding frame.
    [[nodiscard]] MipSample sample(Rect original,float width,float height) const noexcept;
private:
    struct Chain {
        Rect source;
        std::uint32_t begin, end;
    };
    std::uint32_t width_{},height_{};
    std::vector<std::uint8_t> indices_;
    std::vector<Chain> chains_;
    std::vector<Rect> levels_;
    // Immutable bounded lookup for repeated submissions of the same
    // catalogue. Unusual sizes and collisions retain ordered search.
    std::vector<std::uint32_t> lookup_;
    [[nodiscard]] const Chain* find(Rect source) const noexcept;
};

} // namespace meridian::pixels
