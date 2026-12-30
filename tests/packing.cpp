#include "check.hpp"
#include <meridian/archive.hpp>
#include <meridian/loader.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

namespace {
using namespace meridian;
using U8=std::uint8_t;
using U16=std::uint16_t;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr auto compact=ArchivePacking::compact;
constexpr SaveInfo info{109,1234,56789};

struct Output { std::string bytes; ArchiveId id; };
Output encode(std::span<const U8> body,ArchivePacking mode,std::size_t chunk=0) {
    std::ostringstream storage(std::ios::binary);
    ArchiveWriter out(storage,info,mode);
    out.begin({7,2,body.size()});
    while (!body.empty()) {
        const auto count=std::min(chunk?chunk:body.size(),body.size());
        out.array<U8>(body.first(count));
        body=body.subspan(count);
    }
    out.end();
    out.begin({9,1,4});
    out.integer<U32>(45);
    out.end();
    out.finish();
    return {storage.str(),out.identity()};
}
ArchiveId decode(const std::string& bytes,std::span<const U8> body,bool packed=true) {
    std::istringstream storage(bytes,std::ios::binary);
    ArchiveReader in(storage,{body.size()+4,2});
    CHECK(in.compact()==packed && in.info()==info);
    CHECK(in.expect(7,2).bytes==body.size());
    std::array<U8,599> buffer;
    while (!body.empty()) {
        const auto count=std::min(body.size(),buffer.size());
        in.array<U8>(std::span{buffer}.first(count));
        CHECK(!std::memcmp(body.data(),buffer.data(),count));
        body=body.subspan(count);
    }
    in.end();
    CHECK(in.expect(9).bytes==4 && in.integer<U32>()==45);
    in.end();
    in.finish();
    return in.identity();
}
void roundtrip(const std::vector<U8>& bytes,std::size_t limit=0) {
    auto legacy=encode(bytes,ArchivePacking::raw);
    auto packed=encode(bytes,compact);
    auto odd=encode(bytes,compact,373);
    CHECK(legacy.id==packed.id && odd.id==packed.id);
    CHECK(decode(legacy.bytes,bytes,false)==legacy.id);
    CHECK(decode(packed.bytes,bytes)==legacy.id);
    CHECK(decode(odd.bytes,bytes)==legacy.id);
    if (limit) CHECK(packed.bytes.size()<limit);
}
template<class T,class F>
void exercise(std::size_t count,F f,std::size_t limit=0) {
    std::vector<U8> bytes(count*sizeof(T));
    for (std::size_t i=0;i<count;++i) {
        const auto x=static_cast<T>(f(i));
        std::memcpy(bytes.data()+i*sizeof(T),&x,sizeof(T));
    }
    roundtrip(bytes,limit);
}
void inspect(const std::string& s,ReadLimits limits={}) {
    std::istringstream stream(s,std::ios::binary);
    ArchiveReader in(stream,limits);
    while (in.next()) in.skip();
    in.finish();
}
// Build a correctly checksummed outer record, including deliberately
// ill-formed payloads, to exercise validation beyond the transport checksum.
std::string record(U32 plain,U32 code,std::string data) {
    std::array<U32,3> header{plain,static_cast<U32>(data.size()),code};
    auto h=std::as_bytes(std::span{header});
    const auto check=crc32c(std::as_bytes(std::span{data}),crc32c(h));
    std::string s="PKMRDN01";
    s.append(reinterpret_cast<const char*>(h.data()),h.size());
    s+=data;
    s.append(reinterpret_cast<const char*>(&check),sizeof(check));
    return s;
}
void rejects() {
    std::vector<U8> body(2048,5);
    auto good=encode(body,compact).bytes;
    for (std::size_t i=0;i<good.size();++i) {
        THROWS_AS(ArchiveError,inspect(good.substr(0,i)));
        for (int b=0;b<8;++b) {
            auto broken=good;
            broken[i]^=static_cast<char>(1u<<b);
            THROWS_AS(ArchiveError,inspect(broken));
        }
    }
    THROWS_AS(ArchiveError,inspect(good+"x"));
    THROWS_AS(ArchiveError,inspect(good,{body.size()+3,2}));
    THROWS_AS(ArchiveError,inspect(good,{body.size()+4,1}));
    const auto raw=encode(body,ArchivePacking::raw).bytes;
    inspect(record(static_cast<U32>(raw.size()),0,raw));
    THROWS_AS(ArchiveError,inspect(record(static_cast<U32>(raw.size()+1),0,raw+"x")));
    THROWS_AS(ArchiveError,inspect(record(65537,0,"abc")));
    THROWS_AS(ArchiveError,inspect(record(0,0,"")));
    THROWS_AS(ArchiveError,inspect(record(300,0,"x")));
    THROWS_AS(ArchiveError,inspect(record(5,0,"xxxxxx")));
    THROWS_AS(ArchiveError,inspect(record(8,0x101,std::string(3,'\xff'))));
    THROWS_AS(ArchiveError,inspect(record(128,0x101,std::string(3,'\0'))));
    THROWS_AS(ArchiveError,inspect(record(128,0x402,std::string(8,'\0'))));
    THROWS_AS(ArchiveError,inspect(record(128,0x10403,std::string(36,'\xff'))));
    for (auto code:{1u,2u,3u,4u,255u,0xffffffffu,0x110402u,0x10402u,0x10303u}) {
        THROWS_AS(ArchiveError,inspect(record(64,code,"xx")));
    }
}
void file() {
    const auto path=std::filesystem::temp_directory_path()/
        ("meridian-packed-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CHECK(!std::filesystem::exists(path));
    U64 bytes=0;
    std::vector<U64> data(500000);
    for (std::size_t i=0;i<data.size();++i) data[i]=UINT64_MAX-(i/4);
    auto emit=[&](ArchiveWriter& out) {
        out.begin({1,1,8*data.size()});
        out.array<U64>(data);
        out.end();
    };
    auto id=save_atomic(path,info,emit,{0,[&](auto physical){bytes=physical;},compact});
    CHECK(bytes==std::filesystem::file_size(path) && bytes<5000);
    THROWS_AS(std::runtime_error,save_atomic(path,info,emit,
        {0,[](U64){throw std::runtime_error("interrupted");},compact}));
    AsyncLoader<std::vector<U64>> loader;
    CHECK(loader.submit(path,{},[&](ArchiveReader& r) {
        CHECK(r.compact() && r.expect(1).bytes==data.size()*8);
        std::vector<U64> result(data.size());
        r.array<U64>(result);
        r.end();
        return result;
    }));
    auto restored=loader.join();
    CHECK(restored.identity==id && data==restored.value);
    CHECK(std::filesystem::remove(path));
}
} // namespace

int main() {
    for (auto n:{0,1,31,255,256,511,513,1023,1024,4096,65535,65536,65537,131093})
        exercise<U8>(n,[](auto i){return mix64(i);});
    for (auto n:{256u,1024u,65536u,65537u,900123u})
        roundtrip(std::vector<U8>(n,77),n>1000?2000:0);
    exercise<U32>(131072,[](auto i){return (i/4)+77;},1000);
    exercise<U64>(16000,[](auto i){return UINT64_MAX-200+i*3;},512);
    exercise<U64>(8192,[](auto i){return UINT64_MAX-(mix64(i)&0x7fffffff);},34000);
    exercise<U32>(32768,[](auto i){return 1000000+(mix64(i)&0xffff);},67000);
    exercise<U16>(8192,[](auto i){return 500+(mix64(i)&255);},9000);
    exercise<U32>(3*4000,[](auto i){return i%3==1?i/128:1;},3000);
    for (unsigned i=0;i<70;++i) {
        std::vector<U8> bytes(256+mix64(i)%139377);
        const auto width=1+mix64(i+70)%32;
        for (std::size_t j=0;j<bytes.size();++j)
            bytes[j]=static_cast<U8>(mix64(j%width+j/977)^((j+i)%717==0?1:0));
        roundtrip(bytes);
    }
    rejects();
    file();
}
