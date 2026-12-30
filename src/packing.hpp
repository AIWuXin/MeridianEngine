#pragma once
#include <meridian/archive.hpp>
#include <array>

namespace meridian::detail {
// Optional physical envelope. The inner archive, chunk sizes, application
// records and identity remain byte-for-byte independent of storage choices.
constexpr std::size_t pack_limit=65536;
using PackBuffer=std::array<std::byte,pack_limit>;
class PackWriter {
    std::ostream& sink_;
    PackBuffer pending_,scratch_;
    std::size_t used_{};
    void block(std::span<const std::byte> plain);
public:
    explicit PackWriter(std::ostream& out);
    void emit(std::span<const std::byte> data);
    void flush();
};

class PackReader {
    std::istream& source_;
    PackBuffer plain_,encoded_;
    std::size_t begin_{},end_{};
    void fetch();
public:
    explicit PackReader(std::istream& in);
    void read(std::span<std::byte> data);
    bool empty() const noexcept { return begin_==end_; }
};
} // namespace meridian::detail
