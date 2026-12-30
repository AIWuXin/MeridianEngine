#pragma once

#include <meridian/tiles.hpp>
#include <functional>
#include <span>

namespace meridian::planet {

struct DecodedCacheStats {
    std::uint64_t capacity{},pages{},bytes{}; // Pages, pages, decoded payload bytes.
    std::uint64_t hits{},misses{},replaced{},invalidated{};
};

// Decoding is independent of the render API. The loader owns its planner,
// bounds queued work, discards obsolete tickets and performs all uploads on
// the calling thread. A decoder must be thread-safe and eventually return.
class TileStream {
public:
    using Decode = std::function<void(Cell, std::span<std::uint8_t>)>;
    using Upload = std::function<void(std::uint32_t, std::span<const std::uint8_t>)>;
    // Optional host memory for decoded, successfully uploaded non-root
    // pages. Whole pages only. Metadata and in-flight data are separate.
    // As with the resident cache, use invalidate() after editing sources.
    TileStream(TileBudget budget, std::uint32_t bytes_per_page, std::uint32_t workers,
               Decode decode, std::uint64_t cache_bytes=0);
    ~TileStream();
    TileStream(const TileStream&) = delete;
    TileStream& operator=(const TileStream&) = delete;

    // Decode and publish the six fallback tiles before the first frame.
    void roots(const Upload& upload);
    // Blocking initial load for a fixed pose. Process uploads on the caller,
    // wait for decoders without polling. Returns false if GPU slots prevent
    // refinement. A ready view may still have speculative work queued.
    [[nodiscard]] bool prime(const Camera& camera,const Upload& upload);
    // workers == 0 gives synchronous, reproducible loading for captures.
    // With workers, enqueue and upload limits are independent. Decoder
    // exceptions return to the caller. A new update may request the page again.
    // An optional predicted view borrows unused capacity for prefetch.
    // Primary work is prioritized before background jobs at both queues.
    std::span<const TileRef> update(const Camera& camera, std::uint32_t issue_limit,
                                   std::uint32_t upload_limit, const Upload& upload,
                                   const Camera* lookahead=nullptr);
    // Same loading and residency limits as update. Pass a short ordered
    // sequence of anticipated camera poses, nearest or most important first.
    std::span<const TileRef> update_path(const Camera& camera,std::uint32_t issue_limit,
        std::uint32_t upload_limit,const Upload& upload,std::span<const Camera> path);
    // Same leaf span returned by the most recent update. Owner thread
    // only, valid until the next update. Use TileRef::source() when
    // inspecting the texture behind a progressive quadrant.
    [[nodiscard]] std::span<const TileRef> visible() const noexcept;
    void invalidate(Cell cell);
    void invalidate(const TileChanges& changes);
    [[nodiscard]] TileStats stats() const noexcept;
    [[nodiscard]] DecodedCacheStats cache_stats() const noexcept;
    [[nodiscard]] std::size_t backlog() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace meridian::planet
