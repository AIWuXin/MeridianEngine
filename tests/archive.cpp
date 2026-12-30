#include "check.hpp"
#include <meridian/codec.hpp>
#include <array>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace meridian;
using U32 = std::uint32_t;
using U64 = std::uint64_t;
const SaveInfo info{455, UINT64_MAX, 1};
using Rows = Table<U64,std::int16_t,U32>;

std::string encode() {
    Rows t;
    t.append(6);
    CHECK(t.erase(t.handle_at(4)));
    CHECK(t.erase(t.handle_at(2)));
    t.column<0>()[5] = 0x12345678abcdef01ULL;
    t.column<1>()[0] = -111;
    const std::array<Event,2> events{Event{4,0,0,0,9}, Event{UINT64_MAX-4,1,7,2,11}};
    Transit v(3,{{0,1,{4,1}},{1,2,{}}});
    CHECK(v.submit({UINT64_MAX,0,2}));
    CHECK(v.submit({4,0,1}));
    CHECK(v.step().empty());
    std::ostringstream out(std::ios::binary);
    ArchiveWriter writer(out, info);
    write_table(writer, 1, t);
    write_events(writer, 2, events);
    write_transit(writer, 3, v.snapshot());
    writer.begin({4,1,0});
    writer.end();
    writer.finish();
    THROWS_AS(ArchiveError, writer.finish());
    return out.str();
}
void decode(const std::string& bytes) {
    std::istringstream input(bytes, std::ios::binary);
    ArchiveReader reader(input);
    CHECK(reader.info() == info);
    auto t = read_table<U64, std::int16_t, U32>(reader,1,6);
    CHECK(t.size() == 4 && t.create().slot == 2 && t.create().slot == 4);
    CHECK(t.column<0>()[5] == 0x12345678abcdef01ULL && t.column<1>()[0] == -111);
    auto events = read_events(reader,2,2);
    CHECK(events.size() == 2 && events[1].tick == UINT64_MAX-4 && events[1].payload == 11);
    auto state = read_transit(reader,3);
    Transit t2(1,{});
    CHECK(t2.restore(state));
    CHECK(state == t2.snapshot());
    CHECK(t2.counts().queued == 1 && t2.counts().moving == 1);
    CHECK(reader.expect(4).bytes == 0);
    reader.skip();
    reader.finish();
    CHECK(!reader.next());
}
void verify(const std::string& data, ReadLimits limits = {}) {
    std::istringstream input(data,std::ios::binary);
    ArchiveReader reader(input,limits);
    while (reader.next()) reader.skip();
}

void buffered_files() {
    namespace fs=std::filesystem;
    const auto path=fs::current_path()/"archive-buffered-test.bin";
    CHECK(!fs::exists(path));
    THROWS_AS(ArchiveError,ArchiveInput{path});
    THROWS_AS(ArchiveError,ArchiveInput{path,0});
    THROWS_AS(ArchiveError,ArchiveInput{path,UINT32_MAX});
    WriteOptions bad;
    bad.block_bytes=UINT32_MAX;
    THROWS_AS(ArchiveError,save_atomic(path,info,[](auto&){},bad));
    CHECK(!fs::exists(path));
    const std::string payload(65'791,'Z');
    auto produce=[&](ArchiveWriter& writer) {
        writer.begin({1,1,payload.size()});
        writer.write(std::as_bytes(std::span{payload}));
        writer.end();
    };
    ArchiveId expected{};
    for (const auto packing:{ArchivePacking::raw,ArchivePacking::compact}) {
        WriteOptions blocks;
        blocks.packing=packing;
        blocks.block_bytes=331;
        U64 previous=0;
        blocks.progress=[&](U64 n) {
            CHECK(n>previous && n-previous<=331);
            previous=n;
        };
        auto id=save_atomic(path,info,produce,blocks);
        CHECK(previous==fs::file_size(path));
        if (packing==ArchivePacking::raw) expected=id;
        else CHECK(id==expected);
        blocks.progress={};
        auto next=save_atomic(path,info,produce,blocks);
        CHECK(next==id && fs::file_size(path)==previous);
        auto load=[&](U32 block) {
            ArchiveInput file(path,block);
            ArchiveReader r(file);
            CHECK(r.expect(1).bytes==payload.size());
            std::string bytes(payload.size(),' ');
            r.read(std::as_writable_bytes(std::span{bytes}));
            r.end();
            r.finish();
            CHECK(bytes==payload && r.identity()==expected);
        };
        for (U32 width:{1u,31u,65'536u,static_cast<U32>(previous),archive_block_bytes})
            load(width);
        { std::ofstream tail(path,std::ios::binary|std::ios::app); tail.put('X'); }
        THROWS_AS(ArchiveError,load(static_cast<U32>(previous)));
        fs::resize_file(path,previous-1);
        THROWS_AS(ArchiveError,load(128));
    }
    CHECK(fs::remove(path));
}

void atomic_test() {
    namespace fs = std::filesystem;
    const auto path = fs::current_path() / "archive-test.bin";
    CHECK(!fs::exists(path));
    auto read = [&]() {
        std::ifstream input(path,std::ios::binary);
        ArchiveReader reader(input);
        reader.finish();
        return reader.info().tick;
    };
    save_atomic(path,info,[](auto&) {});
    CHECK(read() == 1);
    THROWS_AS(ArchiveError, save_atomic(path,{0,0,9},[](auto& w) {
        w.begin({1,1,5});
        w.end();
    }));
    CHECK(read() == 1);
    save_atomic(path,{0,0,17},[](auto&) {});
    CHECK(read() == 17);
    CHECK(fs::remove(path));
}

void load_format() {
    Transit t(2,{{0,1,{1,3}}});
    CHECK(t.submit({1,0,1,1,2,3}) && t.submit({2,0,1,1,2,1}));
    CHECK(t.step().empty());
    std::stringstream bytes;
    ArchiveWriter w(bytes,info);
    write_transit(w,1,t.snapshot());
    w.finish();
    ArchiveReader r(bytes);
    auto image=read_transit(r,1);
    r.finish();
    CHECK(image==t.snapshot());
    Transit restored(1,{});
    CHECK(restored.restore(std::move(image)) && restored.queue_load(0)==1);
    CHECK(restored.step().front().id==1 && restored.step().front().id==2);
}

int main() {
    load_format();
    const std::string sample = "123456789";
    const auto bytes = std::as_bytes(std::span{sample});
    CHECK(crc32c(bytes) == 0xe3069283u);
    CHECK(crc32c(bytes.subspan(4),crc32c(bytes.first(4))) == 0xe3069283u);
    const auto data = encode();
    CHECK(encode() == data);
    decode(data);
    verify(data);
    for (std::size_t i = 0; i < data.size(); ++i) {
        THROWS_AS(ArchiveError, verify(data.substr(0,i)));
        auto corrupt = data;
        corrupt[i] ^= 1;
        THROWS_AS(ArchiveError, verify(corrupt));
    }
    THROWS_AS(ArchiveError, verify(data+"x"));
    THROWS_AS(ArchiveError, verify(data,{16,10}));
    THROWS_AS(ArchiveError, verify(data,{UINT64_MAX,3}));
    std::istringstream input(data,std::ios::binary);
    ArchiveReader r(input);
    THROWS_AS(ArchiveError, read_table<U64,std::uint16_t,U32>(r,1,6));
    std::istringstream small(data,std::ios::binary);
    ArchiveReader r2(small);
    THROWS_AS(ArchiveError, read_table<U64,std::int16_t,U32>(r2,1,5));
    std::ostringstream out;
    ArchiveWriter w(out, info);
    THROWS_AS(ArchiveError, w.begin({0,0,0}));
    w.begin({1,1,2});
    THROWS_AS(ArchiveError, w.integer<U32>(7));
    w.integer<std::int16_t>(-1);
    w.end();
    THROWS_AS(ArchiveError, w.begin({1,2,0}));
    THROWS_AS(ArchiveError, write_events(w,2,std::array{Event{},Event{}}));
    atomic_test();
    buffered_files();
}
