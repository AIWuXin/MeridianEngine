#pragma once

#include <meridian/pixels.hpp>
#include <meridian/grid_projection.hpp>
#include <meridian/tiles.hpp>
#include <array>
#include <memory>
#include <optional>
#include <string>

namespace meridian::d3d11 {

enum class Device { hardware, software };
struct Config {
    planet::Viewport viewport{1280,720};
    std::uint32_t tile_slots = 1024;       // Up to 8192.
    void* native_window = nullptr;         // HWND, or null for offscreen.
    Device device = Device::hardware;
    // Start texture lookup at a bounded window of visible cells per face.
    // Disable for pixel comparisons with the six-root reference traversal.
    bool surface_windows = true;
};
struct Ring {
    planet::Vec normal{0,1,0};    // World-space axis, fixed during camera motion.
    float inner=1.25f,outer=1.75f; // In planet radii.
    float opacity=0;              // Disabled by default.
    float shadow=.45f;            // [0,1] attenuation on ground.
    std::uint32_t tint=pixels::rgba(0xc2d7ec);
};
struct Lighting {
    std::uint32_t palette = 0;
    planet::Vec sun{-0.5,0.6,0.8};
    float shading = 0;                    // [0,1] surface illumination
    float atmosphere = 0;                 // [0,1] limb and sky
    std::uint32_t sky = pixels::rgba(0x0b1228);
    std::uint32_t rim = pixels::rgba(0x74ddff);
    Ring ring{};
};
struct FrameStats {
    std::uint32_t instances{}, terrain_pages{}, draw_calls{};
    std::uint64_t uploaded_bytes{};
    std::uint64_t cached_pixels{}; // Level-zero pixels written, not mip work.
    std::uint32_t composites{};
    // Terrain directory entries sent, leaves at the entry level, and
    // maximum remaining child reads for the submitted terrain patches.
    std::uint32_t surface_nodes{},direct_pages{},max_tree_steps{};
};

// Timestamp deltas in submission order. A disjoint clock or invalid sample
// produces a result with valid=false, never a fabricated zero-cost frame.
// Intervals can include GPU idle time while waiting for further submissions.
struct GpuTiming {
    static constexpr std::uint32_t max_intervals=8;
    std::uint64_t tag{};
    std::uint32_t count{};
    bool valid{};
    std::array<double,max_intervals> milliseconds{};
};

// Device-local, reconstructible, premultiplied RGBA image of a sorted
// sprite batch. Does not reference world records, atlas or palette data.
class SpriteLayer {
public:
    SpriteLayer() noexcept;
    ~SpriteLayer();
    SpriteLayer(SpriteLayer&&) noexcept;
    SpriteLayer& operator=(SpriteLayer&&) noexcept;
    SpriteLayer(const SpriteLayer&)=delete;
    SpriteLayer& operator=(const SpriteLayer&)=delete;
    [[nodiscard]] planet::Viewport size() const noexcept;
    [[nodiscard]] std::uint64_t bytes() const noexcept; // Texels including mip chain.
private:
    friend class Renderer;
    struct Storage;
    std::unique_ptr<Storage> storage_;
};

// Screen-space, single-level RGBA of a sorted batch, independent of its
// source atlas. Use while both the projection and the artwork are unchanged.
// Move-only like SpriteLayer. Its contents belong to one graphics device.
class ScreenDetail {
public:
    [[nodiscard]] planet::Viewport size() const noexcept { return image_.size(); }
    [[nodiscard]] std::uint64_t bytes() const noexcept { return image_.bytes(); }
private:
    friend class Renderer;
    SpriteLayer image_;
};

struct LayerVertex {
    float x,y;          // Screen pixels.
    float u,v;          // Normalized texture coordinates.
    float facing=1;     // Negative values clip to the back hemisphere.
};
// Texture corners in local grid cells. u and v are displacements from
// origin. Subdivide for a curved patch, e.g. 8x8. Output is a triangle list.
struct LayerMapping {
    planet::Point origin,u,v;
};
void project_layer(const planet::GridProjection& projection,LayerMapping mapping,
                   std::uint32_t columns,std::uint32_t rows,std::vector<LayerVertex>& out);

// Immediate-context owner. The engine core and the planet math library
// do not depend on this backend. All methods run on the render thread.
class Renderer {
public:
    static constexpr std::uint32_t tile_side = 64;
    static constexpr std::uint32_t max_tile_slots = 8192;
    explicit Renderer(Config config);
    ~Renderer();
    Renderer(Renderer&&) noexcept;
    Renderer& operator=(Renderer&&) noexcept;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    [[nodiscard]] std::string adapter() const;
    void resize(planet::Viewport viewport);
    void palettes(std::span<const pixels::Palette> banks);
    void atlas(std::uint32_t width, std::uint32_t height,
               std::span<const std::uint8_t> texels);
    void upload(std::uint32_t slot, std::span<const std::uint8_t> texels);
    void begin(std::uint32_t clear_color);
    void surface(const planet::Camera& camera, std::span<const planet::TileRef> leaves,
                 Lighting light = {});
    void sprites(std::span<const pixels::Instance> instances);
    // Submit both ordered parts with one instance stream upload.
    void cutaway(const pixels::CutawayPass& pass);
    // Record a static layer using sprite coordinates in the layer's own
    // viewport. Subsequent palette changes require rebaking the layer.
    [[nodiscard]] SpriteLayer bake(planet::Viewport size,std::span<const pixels::Instance> instances);
    // Replace a rectangle with transparency plus ALL overlapping sprites
    // in full-layer coordinates. Outside pixels on level zero are retained.
    void redraw(SpriteLayer& layer,pixels::Rect area,std::span<const pixels::Instance> instances);
    // Optional live batch in screen coordinates. Mix the two resolved
    // layers in premultiplied space, then composite once over the scene.
    // Live pixels outside the mesh are intentionally clipped.
    void composite(const SpriteLayer& layer,std::span<const LayerVertex> mesh,
                   float opacity=1,float detail=0,std::span<const pixels::Instance> live={});
    // Resolve once, then vary opacity, blend or underlying scenery without
    // sorting or uploading the same batch again. Reuses the allocation when
    // its size is unchanged. A failed recording leaves the target empty.
    void resolve_detail(ScreenDetail& target,std::span<const pixels::Instance> live);
    void composite_resolved(const SpriteLayer& layer,std::span<const LayerVertex> mesh,
                            float opacity,float detail,const ScreenDetail& resolved);
    // One optional, independently updateable RGBA atlas for application
    // UI. Inputs use straight alpha, in pixels::rgba order. Updates are
    // tightly packed rectangles. Overlay ignores depth, preserves draw
    // order and samples nearest texels. Use palette 0 and no mip transition.
    void canvas(std::uint32_t width,std::uint32_t height,std::span<const std::uint32_t> rgba);
    void update_canvas(pixels::Rect area,std::span<const std::uint32_t> rgba);
    void overlay(std::span<const pixels::Instance> instances);
    void present(bool sync = true);
    // Optional, render-thread-only. begin_timing returns false when
    // unsupported, already open, or all slots await collection. Up to
    // seven marks per sample, plus end_timing for the last interval.
    // poll_timing reads the oldest completed result without flushing or
    // waiting. Present normally or call wait() in a synchronous tool.
    static constexpr std::uint32_t timing_slots=8;
    [[nodiscard]] bool begin_timing(std::uint64_t tag);
    [[nodiscard]] bool mark_timing() noexcept;
    [[nodiscard]] bool end_timing() noexcept;
    [[nodiscard]] std::optional<GpuTiming> poll_timing();
    // Synchronous tools for tests, captures and timing. Exclude readback
    // from the normal draw loop.
    void wait();
    [[nodiscard]] std::vector<std::uint32_t> readback();
    [[nodiscard]] FrameStats stats() const noexcept;
private:
    void quads(std::span<const pixels::Instance> instances,bool interface_layer,bool recording=false,
               const pixels::CutawayPass* pass=nullptr);
    void record(SpriteLayer& target,planet::Viewport size,pixels::Rect area,
                std::span<const pixels::Instance> instances);
    void mix(const SpriteLayer& layer,std::span<const LayerVertex> mesh,float opacity,
             float detail,std::span<const pixels::Instance> live,const ScreenDetail* resolved);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace meridian::d3d11
