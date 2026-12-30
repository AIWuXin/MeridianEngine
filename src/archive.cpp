#include <meridian/archive.hpp>
#include "packing.hpp"
#include <meridian/deadline.hpp>
#include <vector>
#include <utility>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <string>

namespace meridian {
namespace {
namespace fs = std::filesystem;
constexpr std::array<char, 8> magic{'M','E','R','I','D','I','A','N'};
constexpr std::uint32_t format = 1;
constexpr std::uint64_t trailer = 0x21444e454e44524dULL;

template<DiskInteger T>
void put(std::byte* out, T value) { std::memcpy(out, &value, sizeof(value)); }
template<DiskInteger T>
T get(const std::byte* in) {
    T result;
    std::memcpy(&result, in, sizeof(result));
    return result;
}
std::array<std::byte,16> metadata(ChunkInfo chunk) {
    std::array<std::byte,16> b;
    put(b.data(), chunk.tag);
    put(b.data()+4, chunk.revision);
    put(b.data()+8, chunk.bytes);
    return b;
}

void check(bool valid, const char* reason) {
    if (!valid) throw ArchiveError(reason);
}
// Fixed-size blocks decouple application chunk sizes from disk bursts.
// Throttle only the background writer. Simulation time never enters here.
class PacedOutput : public std::streambuf {
    using Clock=DeadlineWait::Clock;
    std::ostream& file_;
    WriteOptions options_;
    std::vector<char> bytes_;
    DeadlineWait wait_;
    Clock::time_point target_=Clock::now();
    std::uint64_t total_{};

    void drain() {
        const auto n=pptr()-pbase();
        if (!n) return;
        file_.write(pbase(),n);
        check(file_.good(),"cannot write archive block");
        total_+=static_cast<std::uint64_t>(n);
        setp(bytes_.data(),bytes_.data()+bytes_.size());
        if (options_.progress) options_.progress(total_);
        if (options_.bytes_per_second) {
            const auto duration=std::chrono::duration<double>(
                static_cast<double>(n)/static_cast<double>(options_.bytes_per_second));
            // Bound accumulated credit after a filesystem stall. A slow
            // device must not trigger an unbounded catch-up burst.
            const auto amount=std::chrono::duration_cast<Clock::duration>(duration);
            const auto now=Clock::now();
            target_=std::max(now,target_+amount);
            if (target_>now) wait_.until(target_);
        }
    }
    std::streamsize xsputn(const char* src,std::streamsize n) override {
        std::streamsize done=0;
        while (done<n) {
            const auto take=std::min<std::streamsize>(epptr()-pptr(),n-done);
            std::memcpy(pptr(),src+done,static_cast<std::size_t>(take));
            pbump(static_cast<int>(take));
            done+=take;
            if (pptr()==epptr()) drain();
        }
        return done;
    }
    int_type overflow(int_type c) override {
        drain();
        if (!traits_type::eq_int_type(c,traits_type::eof())) {
            *pptr()=traits_type::to_char_type(c);
            pbump(1);
        }
        return traits_type::not_eof(c);
    }
    int sync() override { drain(); return 0; }
public:
    PacedOutput(std::ostream& file,WriteOptions options)
        : file_(file), options_(std::move(options)) {
        const auto ceiling=options_.block_bytes?options_.block_bytes:archive_block_bytes;
        const auto rate=options_.bytes_per_second;
        const auto quantum=rate?std::clamp<std::uint64_t>(rate/128,1,ceiling):ceiling;
        bytes_.resize(static_cast<std::size_t>(quantum));
        setp(bytes_.data(),bytes_.data()+bytes_.size());
    }
};
}

class ArchiveInput::Source final : public std::streambuf {
    std::ifstream file_;
    std::unique_ptr<char[]> buffer_;
    std::uint32_t size_;
    int_type underflow() override {
        if (file_.eof()) return traits_type::eof();
        file_.read(buffer_.get(),size_);
        check(!file_.bad() && (!file_.fail() || file_.eof()),"cannot read archive file");
        const auto n=file_.gcount();
        if (!n) return traits_type::eof();
        setg(buffer_.get(),buffer_.get(),buffer_.get()+n);
        return traits_type::to_int_type(*gptr());
    }
public:
    Source(const std::filesystem::path& path,std::uint32_t bytes):size_(bytes) {
        check(bytes && bytes<=archive_max_block_bytes,"invalid input block size");
        file_.open(path,std::ios::binary);
        check(file_.good(),"cannot open archive");
        buffer_=std::make_unique_for_overwrite<char[]>(bytes);
    }
};

ArchiveInput::ArchiveInput(const std::filesystem::path& path,std::uint32_t bytes)
    :std::istream(nullptr),source_(std::make_unique<Source>(path,bytes)) {
    rdbuf(source_.get());
}
ArchiveInput::~ArchiveInput()=default;

ArchiveWriter::~ArchiveWriter()=default;
ArchiveReader::~ArchiveReader()=default;
void ArchiveWriter::emit(std::span<const std::byte> b) {
    if (b.empty()) return;
    if (packed_) packed_->emit(b);
    else {
        out_.write(reinterpret_cast<const char*>(b.data()),static_cast<std::streamsize>(b.size()));
        check(out_.good(),"cannot write archive");
    }
}
void ArchiveWriter::checksum() {
    emit(std::as_bytes(std::span{&crc_,1}));
}
void ArchiveWriter::raw(std::span<const std::byte> b) {
    emit(b);
    if (!b.empty()) crc_=crc32c(b,crc_);
}
ArchiveWriter::ArchiveWriter(std::ostream& output,SaveInfo info,ArchivePacking packing)
    : out_(output),info_(info) {
    if (packing==ArchivePacking::compact) packed_=std::make_unique<detail::PackWriter>(out_);
    else check(packing==ArchivePacking::raw,"unknown storage encoding");
    std::array<std::byte,32> b;
    std::memcpy(b.data(), magic.data(), magic.size());
    put(b.data()+8, format);
    put(b.data()+12, info.schema);
    put(b.data()+16, info.content);
    put(b.data()+24, info.tick);
    raw(b);
    checksum();
}
ArchiveId ArchiveWriter::identity() const {
    check(finished_, "incomplete archive");
    return {info_,crc_};
}
void ArchiveWriter::begin(ChunkInfo chunk) {
    check(!finished_ && !open_ && chunk.tag > tag_, "invalid chunk order or writer state");
    raw(metadata(chunk));
    tag_ = chunk.tag;
    remaining_ = chunk.bytes;
    ++count_;
    open_ = true;
}
void ArchiveWriter::write(std::span<const std::byte> b) {
    check(open_ && b.size() <= remaining_, "write beyond chunk");
    raw(b);
    remaining_ -= b.size();
}
void ArchiveWriter::end() {
    check(open_ && remaining_ == 0, "incomplete chunk");
    checksum();
    open_ = false;
}
void ArchiveWriter::finish() {
    check(!open_ && !finished_, "incomplete archive");
    raw(metadata({0, count_, trailer}));
    checksum();
    if (packed_) packed_->flush();
    finished_ = true;
}

void ArchiveReader::receive(std::span<std::byte> b) {
    if (b.empty()) return;
    if (packed_) packed_->read(b);
    else {
        in_.read(reinterpret_cast<char*>(b.data()),static_cast<std::streamsize>(b.size()));
        check(in_.good(),"truncated archive");
    }
}
void ArchiveReader::raw(std::span<std::byte> b) {
    receive(b);
    if (!b.empty()) crc_=crc32c(b,crc_);
}
void ArchiveReader::verify() {
    std::uint32_t expected{};
    receive(std::as_writable_bytes(std::span{&expected,1}));
    check(expected==crc_,"invalid archive checksum");
}
ArchiveReader::ArchiveReader(std::istream& input, ReadLimits limits) : in_(input), limits_(limits) {
    if (input.peek()=='P') packed_=std::make_unique<detail::PackReader>(input);
    std::array<std::byte,32> b;
    raw(b);
    verify();
    check(std::memcmp(b.data(),magic.data(),magic.size()) == 0, "wrong archive signature");
    check(get<std::uint32_t>(b.data()+8) == format, "unsupported archive format");
    info_ = {get<std::uint32_t>(b.data()+12),get<std::uint64_t>(b.data()+16),
             get<std::uint64_t>(b.data()+24)};
}
std::optional<ChunkInfo> ArchiveReader::next() {
    check(!open_, "chunk still open");
    if (finished_) return std::nullopt;
    std::array<std::byte,16> b;
    raw(b);
    const ChunkInfo chunk{get<std::uint32_t>(b.data()),get<std::uint32_t>(b.data()+4),
                         get<std::uint64_t>(b.data()+8)};
    if (!chunk.tag) {
        check(chunk.revision == count_ && chunk.bytes == trailer, "invalid archive footer");
        verify();
        check(!packed_ || packed_->empty(),"unused packed payload");
        check(in_.peek() == std::char_traits<char>::eof() && in_.eof() && !in_.bad(),
              "trailing data or read failure");
        finished_ = true;
        return std::nullopt;
    }
    check(chunk.tag > tag_ && count_ < limits_.chunks, "chunk order or count limit");
    check(chunk.bytes <= limits_.payload, "payload limit");
    tag_ = chunk.tag;
    ++count_;
    limits_.payload -= chunk.bytes;
    remaining_ = chunk.bytes;
    open_ = true;
    return chunk;
}
ChunkInfo ArchiveReader::expect(std::uint32_t tag, std::uint32_t revision) {
    auto chunk = next();
    check(chunk && chunk->tag == tag && chunk->revision == revision, "unexpected chunk or revision");
    return *chunk;
}
void ArchiveReader::read(std::span<std::byte> b) {
    check(open_ && b.size() <= remaining_, "read beyond chunk");
    raw(b);
    remaining_ -= b.size();
}
void ArchiveReader::end() {
    check(open_ && !remaining_, "unread chunk bytes");
    verify();
    open_ = false;
}
void ArchiveReader::skip() {
    std::array<std::byte,8192> scratch;
    while (remaining_)
        read(std::span{scratch}.first(static_cast<std::size_t>(std::min<std::uint64_t>(
            remaining_, scratch.size()))));
    end();
}
void ArchiveReader::finish() {
    check(!next(), "unexpected trailing chunk");
}

ArchiveId ArchiveReader::identity() const {
    check(finished_, "unverified archive");
    return {info_,crc_};
}

ArchiveId save_atomic(const fs::path& destination, SaveInfo info,
                      const std::function<void(ArchiveWriter&)>& produce,WriteOptions options) {
    check(options.block_bytes<=archive_max_block_bytes,"invalid output block size");
    if (destination.filename().empty()) throw ArchiveError("missing save filename");
    fs::path dir;
    const auto seed = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    for (unsigned i = 0; i < 32; ++i) {
        dir = destination.parent_path() / (".meridian-" + std::to_string(mix64(seed + i)));
        if (fs::create_directory(dir)) break;
        if (i == 31) throw ArchiveError("cannot reserve temporary save directory");
    }
    const auto temp = dir / "pending.bin";
    struct Cleanup {
        const fs::path& file;
        const fs::path& folder;
        ~Cleanup() {
            std::error_code ec;
            fs::remove(file, ec);
            fs::remove(folder, ec);
        }
    } cleanup{temp,dir};
    std::ofstream output(temp, std::ios::binary | std::ios::trunc);
    check(output.good(), "cannot open temporary archive");
    const auto packing=options.packing;
    auto write=[&](std::ostream& stream) {
        ArchiveWriter writer(stream,info,packing);
        produce(writer);
        writer.finish();
        return writer.identity();
    };
    ArchiveId identity{};
    if (options.block_bytes || options.bytes_per_second || options.progress) {
        PacedOutput blocks(output,std::move(options));
        std::ostream paced(&blocks);
        paced.exceptions(std::ios::badbit|std::ios::failbit);
        identity=write(paced);
        paced.flush();
    } else identity=write(output);
    output.flush();
    output.close();
    check(output.good(), "cannot flush archive");
    fs::rename(temp, destination);
    return identity;
}

} // namespace meridian
