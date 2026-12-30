#pragma once
#include "scenario.hpp"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace lab {
namespace fs = std::filesystem;
// Compare serialized bytes in a bounded buffer. No sampling and no reliance
// on a matching short checksum when we claim two saves are identical.
class Compare : public std::streambuf {
    ArchiveInput file_;
    std::vector<char> scratch_ = std::vector<char>(256*1024);
    std::uint64_t bytes_{};
public:
    explicit Compare(const fs::path& path) : file_(path) {
        require(file_.good(),"missing baseline");
    }
    std::streamsize xsputn(const char* src, std::streamsize size) override {
        std::streamsize done = 0;
        while (done < size) {
            const auto n = std::min(size-done,static_cast<std::streamsize>(scratch_.size()));
            file_.read(scratch_.data(),n);
            if (!file_.good()) {
                std::cerr<<"archive read failure at offset "<<bytes_+file_.gcount()<<'\n';
                return done;
            }
            if (std::memcmp(src+done,scratch_.data(),static_cast<std::size_t>(n))) {
                const auto first=std::mismatch(src+done,src+done+n,scratch_.data());
                std::cerr<<"first archive mismatch at offset "<<bytes_+(first.first-(src+done))
                         <<" expected="<<static_cast<unsigned>(*first.second&255)
                         <<" actual="<<static_cast<unsigned>(*first.first&255)<<'\n';
                return done;
            }
            done += n;
            bytes_ += n;
        }
        return done;
    }
    std::uint64_t finish() {
        require(file_.peek() == std::char_traits<char>::eof() && !file_.bad(),"short comparison");
        return bytes_;
    }
};
inline ArchiveId save(const Scenario& w,const fs::path& path) {
    return save_atomic(path,w.header(),[&](ArchiveWriter& a){w.save(a);});
}
inline void compare(const Scenario& w,const fs::path& path,ArchivePacking packing=ArchivePacking::raw) {
    Compare buf(path);
    std::ostream sink(&buf);
    ArchiveWriter writer(sink,w.header(),packing);
    w.save(writer);
    writer.finish();
    std::cout << " byte_equal=" << buf.finish();
}

// Reconstruct the canonical stream from a physical file while comparing.
// The result covers metadata, every decoded payload byte, CRCs and EOF.
inline U64 compare_file(const fs::path& physical,const fs::path& canonical,bool compact) {
    Compare baseline(canonical);
    std::ostream target(&baseline);
    ArchiveInput saved(physical);
    require(saved.good(),"missing physical archive");
    ArchiveReader in(saved,{4ULL<<30,256});
    require(in.compact()==compact,"unexpected archive storage");
    ArchiveWriter out(target,in.info());
    std::vector<std::byte> buffer(256*1024);
    while (auto chunk=in.next()) {
        out.begin(*chunk);
        while (in.remaining()) {
            const auto n=static_cast<std::size_t>(std::min<U64>(in.remaining(),buffer.size()));
            auto slice=std::span{buffer}.first(n);
            in.read(slice);
            out.write(slice);
        }
        in.end();
        out.end();
    }
    in.finish();
    out.finish();
    require(in.identity()==out.identity(),"canonical identity changed");
    const auto n=baseline.finish();
    require(n==fs::file_size(canonical),"canonical length mismatch");
    return n;
}
} // namespace lab
