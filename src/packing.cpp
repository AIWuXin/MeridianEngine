#include "packing.hpp"
#include <algorithm>
#include <cstring>
#include <istream>
#include <limits>
#include <ostream>

namespace meridian::detail {
namespace {
using U8=std::uint8_t;
using U16=std::uint16_t;
using U32=std::uint32_t;
using U64=std::uint64_t;
using Byte=std::byte;
using Input=std::span<const Byte>;
using Output=std::span<Byte>;
constexpr std::array<char,8> magic{'P','K','M','R','D','N','0','1'};
constexpr U32 plain=0,runs=1,series=2,range=3;

void valid(bool ok) {
    if (!ok) throw ArchiveError("invalid packed block");
}
template<class T>
T load(const Byte* p) noexcept {
    T x;
    std::memcpy(&x,p,sizeof(x));
    return x;
}
template<class T>
void store(Byte* p,T x) noexcept { std::memcpy(p,&x,sizeof(x)); }
void write_bytes(std::ostream& out,Input s) {
    out.write(reinterpret_cast<const char*>(s.data()),static_cast<std::streamsize>(s.size()));
    if (!out.good()) throw ArchiveError("cannot write packed archive");
}
void read_bytes(std::istream& in,Output s) {
    in.read(reinterpret_cast<char*>(s.data()),static_cast<std::streamsize>(s.size()));
    if (!in.good()) throw ArchiveError("truncated packed archive");
}

struct Encoding {
    U32 code{};
    std::size_t size{};
    explicit operator bool() const noexcept { return size!=0; }
};

// Fixed-width records. Use u16(count-1) so one run can fill a 64 KiB page.
Encoding repeated(Input src,Byte* dst) {
    const auto n=src.size();
    for (U32 w:{1u,2u,4u,8u,12u,16u,24u,32u}) {
        if (n%w) continue;
        const auto middle=(n/(2*w))*w;
        auto same=[&](std::size_t i) {
            return !std::memcmp(src.data()+i,src.data()+i+w,2*w);
        };
        if (!same(0) && !same(middle)) continue;
        if (!std::memcmp(src.data(),src.data()+w,n-w)) {
            store(dst,static_cast<U16>(n/w-1));
            std::memcpy(dst+2,src.data(),w);
            return {runs|(w<<8),w+2};
        }
        std::size_t pos=0,used=0;
        while (pos<n && used+2+w<n) {
            const auto start=pos;
            const auto* record=src.data()+start;
            pos+=w;
            // Compare a whole sequence against itself shifted by one
            // record. This covers repeated assignments without per-row calls.
            const auto stride=w*16;
            while (pos+stride<=n && !std::memcmp(src.data()+pos-w,src.data()+pos,stride))
                pos+=stride;
            while (pos<n && !std::memcmp(record,src.data()+pos,w)) pos+=w;
            store(dst+used,static_cast<U16>((pos-start)/w-1));
            std::memcpy(dst+used+2,record,w);
            used+=2+w;
            // Cut short poor candidates such as a single leading zero word.
            if (pos>=128 && used>pos/2) break;
        }
        if (pos==n && used<n) return {runs|(w<<8),used};
    }
    return {};
}

template<class T>
Encoding progression(Input src,Byte* dst) {
    constexpr U32 width=sizeof(T);
    if (src.size()%width) return {};
    const auto n=src.size()/width;
    auto get=[&](std::size_t i){return load<T>(src.data()+i*width);};
    const auto first=get(0);
    U32 group=1;
    while (group<16 && get(group)==first) ++group;
    const auto step=static_cast<T>(get(group)-first);
    if (!step || n%group) return {};
    auto value=first;
    for (std::size_t i=0;i<n;i+=group) {
        for (U32 j=0;j<group;++j) if (get(i+j)!=value) return {};
        value=static_cast<T>(value+step);
    }
    store(dst,first);
    store(dst+width,step);
    return {series|(width<<8)|(group<<16),width*2};
}
template<class T,class S>
Encoding differences(Input src,Byte* dst,T low) {
    constexpr U32 width=sizeof(T),small=sizeof(S);
    store(dst,low);
    const auto n=src.size()/width;
    for (std::size_t i=0;i<n;++i)
        store(dst+width+i*small,static_cast<S>(load<T>(src.data()+i*width)-low));
    return {range|(width<<8)|(small<<16),width+n*small};
}
template<class T>
Encoding narrow(Input src,Byte* dst) {
    constexpr U32 width=sizeof(T);
    if (src.size()%width) return {};
    const auto n=src.size()/width;
    T lo=std::numeric_limits<T>::max(),hi=0;
    auto scan=[&](std::size_t begin,std::size_t end) {
        for (auto i=begin;i<end;++i) {
            const auto x=load<T>(src.data()+i*width);
            lo=std::min(lo,x);
            hi=std::max(hi,x);
        }
        return static_cast<T>(hi-lo);
    };
    if (scan(0,16)>=(T{1}<<(4*width))) return {};
    const auto spread=scan(16,n);
    if (spread<=UINT8_MAX) return differences<T,U8>(src,dst,lo);
    if constexpr (width>=4) if (spread<=UINT16_MAX) return differences<T,U16>(src,dst,lo);
    if constexpr (width>=8) if (spread<=UINT32_MAX) return differences<T,U32>(src,dst,lo);
    return {};
}
Encoding encode(Input src,Byte* dst) {
    if (src.size()>=256) {
        if (auto c=progression<U64>(src,dst)) return c;
        if (auto c=progression<U32>(src,dst)) return c;
        if (auto c=repeated(src,dst)) return c;
        if (auto c=narrow<U64>(src,dst)) return c;
        if (auto c=narrow<U32>(src,dst)) return c;
        if (auto c=narrow<U16>(src,dst)) return c;
    }
    return {plain,src.size()};
}

template<class T,class S>
void expand(Input src,Output dst) {
    const auto count=dst.size()/sizeof(T);
    valid(src.size()==sizeof(T)+count*sizeof(S));
    const auto base=load<T>(src.data());
    for (std::size_t i=0;i<count;++i) {
        const auto delta=load<S>(src.data()+sizeof(T)+i*sizeof(S));
        valid(base<=std::numeric_limits<T>::max()-delta);
        store(dst.data()+i*sizeof(T),static_cast<T>(base+delta));
    }
}
template<class T>
void restore(U32 mode,U32 arg,Input src,Output dst) {
    if (mode==series && sizeof(T)>=4) {
        valid(src.size()==2*sizeof(T) && arg && arg<=16 && !(dst.size()%(arg*sizeof(T))));
        auto x=load<T>(src.data());
        const auto step=load<T>(src.data()+sizeof(T));
        for (std::size_t i=0;i<dst.size();i+=arg*sizeof(T)) {
            for (U32 j=0;j<arg;++j) store(dst.data()+i+j*sizeof(T),x);
            x=static_cast<T>(x+step);
        }
    } else {
        valid(mode==range);
        if (arg==1) expand<T,U8>(src,dst);
        else if (arg==2 && sizeof(T)>2) expand<T,U16>(src,dst);
        else if (arg==4 && sizeof(T)>4) expand<T,U32>(src,dst);
        else throw ArchiveError("invalid narrowed width");
    }
}
void decode(U32 code,Input src,Output dst) {
    if (!code) {
        valid(src.size()==dst.size());
        std::memcpy(dst.data(),src.data(),src.size());
        return;
    }
    const U32 mode=code&255, w=(code>>8)&255, arg=code>>16;
    valid(w && !(dst.size()%w) && src.size()<dst.size());
    if (mode==runs) {
        valid(!arg && w<=32 && !(src.size()%(w+2)));
        std::size_t pos=0;
        for (std::size_t i=0;i<src.size();i+=w+2) {
            const auto count=1u+load<U16>(src.data()+i);
            valid(count<=(dst.size()-pos)/w);
            auto* start=dst.data()+pos;
            const auto total=count*w;
            std::memcpy(start,src.data()+i+2,w);
            // Duplicate completed prefixes. Adjacent ranges never overlap.
            for (auto used=w;used<total;used*=2)
                std::memcpy(start+used,start,std::min(used,total-used));
            pos+=total;
        }
        valid(pos==dst.size());
    } else if (w==8) restore<U64>(mode,arg,src,dst);
    else if (w==4) restore<U32>(mode,arg,src,dst);
    else if (w==2) restore<U16>(mode,arg,src,dst);
    else throw ArchiveError("invalid packed width");
}
} // namespace

PackWriter::PackWriter(std::ostream& out):sink_(out) {
    write_bytes(sink_,std::as_bytes(std::span{magic}));
}
void PackWriter::block(Input src) {
    const auto c=encode(src,scratch_.data());
    const auto payload=c.code?Input{scratch_}.first(c.size):src;
    const std::array<U32,3> header{static_cast<U32>(src.size()),static_cast<U32>(payload.size()),c.code};
    auto b=std::as_bytes(std::span{header});
    const auto check=crc32c(payload,crc32c(b));
    write_bytes(sink_,b);
    write_bytes(sink_,payload);
    write_bytes(sink_,std::as_bytes(std::span{&check,1}));
}
void PackWriter::flush() {
    if (!used_) return;
    block(Input{pending_}.first(used_));
    used_=0;
}
void PackWriter::emit(Input src) {
    if (src.size()>=1024) {
        flush();
        while (!src.empty()) {
            const auto count=std::min(pack_limit,src.size());
            block(src.first(count));
            src=src.subspan(count);
        }
    } else if (!src.empty()) {
        if (used_+src.size()>pending_.size()) flush();
        std::memcpy(pending_.data()+used_,src.data(),src.size());
        used_+=src.size();
    }
}
PackReader::PackReader(std::istream& in):source_(in) {
    std::array<char,magic.size()> bytes;
    read_bytes(source_,std::as_writable_bytes(std::span{bytes}));
    valid(bytes==magic);
}
void PackReader::fetch() {
    std::array<U32,3> header;
    auto h=std::as_writable_bytes(std::span{header});
    read_bytes(source_,h);
    const auto [size,stored,code]=header;
    valid(size && size<=pack_limit && stored && stored<=size);
    auto payload=Output{encoded_}.first(stored);
    read_bytes(source_,payload);
    U32 checksum{};
    read_bytes(source_,std::as_writable_bytes(std::span{&checksum,1}));
    valid(crc32c(payload,crc32c(h))==checksum);
    decode(code,payload,Output{plain_}.first(size));
    begin_=0;
    end_=size;
}
void PackReader::read(Output dst) {
    while (!dst.empty()) {
        if (empty()) fetch();
        const auto take=std::min(dst.size(),end_-begin_);
        std::memcpy(dst.data(),plain_.data()+begin_,take);
        begin_+=take;
        dst=dst.subspan(take);
    }
}
} // namespace meridian::detail
