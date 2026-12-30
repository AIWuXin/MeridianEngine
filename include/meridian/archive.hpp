#pragma once

#include <meridian/time.hpp>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <istream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <type_traits>

namespace meridian {

struct SaveInfo {
    std::uint32_t schema;         // Defined by the application.
    std::uint64_t content;
    Tick tick;
    bool operator==(const SaveInfo&) const = default;
};
// An identity is only available after writing or checking the whole stream.
// Detects accidental mismatches, not forged input.
struct ArchiveId {
    SaveInfo info;
    std::uint32_t checksum;
    bool operator==(const ArchiveId&) const = default;
};
struct ChunkInfo {
    std::uint32_t tag;            // Nonzero, strictly increasing.
    std::uint32_t revision;
    std::uint64_t bytes;
    bool operator==(const ChunkInfo&) const = default;
};
struct ReadLimits {
    std::uint64_t payload = 2ULL << 30;
    std::uint32_t chunks = 4096;
};
class ArchiveError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Forward-only buffered binary file source. Batches the numerous small
// reads of column pages and packed blocks. Any stream can still be passed
// directly to ArchiveReader. File errors, including open errors, are fatal.
inline constexpr std::uint32_t archive_block_bytes=2u<<20;
inline constexpr std::uint32_t archive_max_block_bytes=16u<<20;
class ArchiveInput final : public std::istream {
public:
    explicit ArchiveInput(const std::filesystem::path& path,
                          std::uint32_t block_bytes=archive_block_bytes);
    ~ArchiveInput() override;
    ArchiveInput(const ArchiveInput&)=delete;
    ArchiveInput& operator=(const ArchiveInput&)=delete;
private:
    class Source;
    std::unique_ptr<Source> source_;
};

// The current SDK targets little-endian machines. File fields are fixed-width
// integers. Object padding, pointers and STL container layouts never go on disk.
static_assert(std::endian::native == std::endian::little);
template<class T>
concept DiskInteger = std::is_integral_v<T> && !std::is_same_v<T, bool> &&
    (sizeof(T) == 1 || sizeof(T) == 2 || sizeof(T) == 4 || sizeof(T) == 8);

// CRC-32C for accidental corruption. A previous finalized result can be
// supplied to continue a stream. This does not authenticate untrusted data.
[[nodiscard]] std::uint32_t crc32c(std::span<const std::byte> bytes,
                                   std::uint32_t previous = 0) noexcept;

namespace detail { class PackWriter; class PackReader; }

// "compact" wraps the canonical byte stream in independently checked,
// bounded numeric blocks. Readers detect either form without seeking.
// Changing physical encoding never changes ArchiveId or journal binding.
enum class ArchivePacking { raw, compact };

class ArchiveWriter {
public:
    ArchiveWriter(std::ostream& output, SaveInfo info, ArchivePacking packing=ArchivePacking::raw);
    ~ArchiveWriter();
    ArchiveWriter(const ArchiveWriter&) = delete;
    ArchiveWriter& operator=(const ArchiveWriter&) = delete;
    [[nodiscard]] SaveInfo info() const noexcept { return info_; }
    [[nodiscard]] ArchiveId identity() const;
    void begin(ChunkInfo chunk);
    void write(std::span<const std::byte> bytes);
    template<DiskInteger T> void integer(T value) { array<T>({&value, 1}); }
    template<DiskInteger T> void array(std::span<const T> values) {
        write(std::as_bytes(values));
    }
    void end();
    void finish();

private:
    void emit(std::span<const std::byte> bytes);
    void raw(std::span<const std::byte> bytes);
    void checksum();
    std::unique_ptr<detail::PackWriter> packed_;
    std::ostream& out_;
    SaveInfo info_;
    std::uint64_t remaining_{};
    std::uint32_t tag_{}, crc_{}, count_{};
    bool open_{}, finished_{};
};

class ArchiveReader {
public:
    explicit ArchiveReader(std::istream& input, ReadLimits limits = {});
    ~ArchiveReader();
    ArchiveReader(const ArchiveReader&) = delete;
    [[nodiscard]] bool compact() const noexcept { return bool(packed_); }
    ArchiveReader& operator=(const ArchiveReader&) = delete;
    [[nodiscard]] SaveInfo info() const noexcept { return info_; }
    [[nodiscard]] ArchiveId identity() const;
    // Read until nullopt. This verifies the footer, final CRC and EOF.
    [[nodiscard]] std::optional<ChunkInfo> next();
    [[nodiscard]] ChunkInfo expect(std::uint32_t tag, std::uint32_t revision = 1);
    [[nodiscard]] std::uint64_t remaining() const noexcept { return remaining_; }
    void read(std::span<std::byte> bytes);
    template<DiskInteger T> T integer() {
        T value{};
        array<T>({&value, 1});
        return value;
    }
    template<DiskInteger T> void array(std::span<T> values) {
        read(std::as_writable_bytes(values));
    }
    void end();
    void skip();                // Drain the chunk, including CRC checking.
    void finish();              // Reject any unexpected trailing chunk.
private:
    void receive(std::span<std::byte> bytes);
    void raw(std::span<std::byte> bytes);
    std::unique_ptr<detail::PackReader> packed_;
    void verify();
    std::istream& in_;
    ReadLimits limits_;
    SaveInfo info_{};
    std::uint64_t remaining_{};
    std::uint32_t tag_{}, crc_{}, count_{};
    bool open_{}, finished_{};
};

// Optional pacing of the physical file writer. Zero means no rate target.
// Progress runs on the writing thread after each bounded block and includes
// the container overhead. It is not a promise of durable storage.
struct WriteOptions {
    std::uint64_t bytes_per_second=0;
    std::function<void(std::uint64_t)> progress;
    ArchivePacking packing=ArchivePacking::raw;
    // 0 uses the underlying stream, or the default block when pacing or
    // reporting progress. A nonzero value opts into bounded block writes.
    std::uint32_t block_bytes=0;
};

// Write to a private temporary path beside the destination and replace it
// only after a successful finish, flush and close. Callback writes chunks.
// Atomic replacement is not a guarantee of power-loss durability.
ArchiveId save_atomic(const std::filesystem::path& destination, SaveInfo info,
                      const std::function<void(ArchiveWriter&)>& produce, WriteOptions options = {});
} // namespace meridian
