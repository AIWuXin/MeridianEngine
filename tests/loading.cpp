#include "check.hpp"
#include <meridian/loader.hpp>
#include <fstream>
#include <memory>
#include <vector>

using namespace meridian;
using U32=std::uint32_t;

int main() {
    namespace fs=std::filesystem;
    const auto path=fs::current_path()/"load-test.bin";
    CHECK(!fs::exists(path));
    const SaveInfo info{7,456,777};
    using Ptr=std::unique_ptr<U32>;
    AsyncLoader<Ptr> loader;
    CHECK(!loader.pending() && !loader.ready());
    THROWS_AS(std::logic_error,loader.join());
    THROWS_AS(std::invalid_argument,loader.submit(path,{},{}));
    auto parse=[](ArchiveReader& r) {
        CHECK(r.expect(1).bytes==4);
        auto p=std::make_unique<U32>(r.integer<U32>());
        r.end();
        return p;
    };
    CHECK(loader.submit(path,{},parse));
    THROWS_AS(ArchiveError,loader.join());
    auto id=save_atomic(path,info,[](auto& writer){
        writer.begin({1,1,4});
        writer.integer(U32{42});
        writer.end();
    });
    std::promise<void> gate;
    auto open=gate.get_future().share();
    CHECK(loader.submit(path,{},[&](auto& r) { open.wait(); return parse(r); }));
    CHECK(loader.pending() && !loader.ready() && !loader.submit(path,{},parse));
    gate.set_value();
    auto result=loader.join();
    CHECK(*result.value==42 && result.identity==id && !loader.pending());
    struct Image {
        U32 data;
        explicit Image(U32 value):data(value) {}
        Image(Image&&)=default;
        Image& operator=(Image&&)=delete;
    };
    AsyncLoader<Image> frozen;
    CHECK(frozen.submit(path,{},[&](ArchiveReader& r){return Image(*parse(r));}));
    auto loaded=frozen.join();
    CHECK(loaded.value.data==42 && loaded.identity==id);
    CHECK(loader.submit(path,{3,1},parse));
    THROWS_AS(ArchiveError,loader.join());
    CHECK(loader.submit(path,{},[](auto&)->Ptr { throw std::runtime_error("application failure"); }));
    THROWS_AS(std::runtime_error,loader.join());
    CHECK(loader.submit(path,{},[](auto&) { return std::make_unique<U32>(555); }));
    THROWS_AS(ArchiveError,loader.join()); // unread chunk
    { std::ofstream extra(path,std::ios::binary|std::ios::app); extra.put('x'); }
    CHECK(loader.submit(path,{},parse));
    THROWS_AS(ArchiveError,loader.join()); // parser succeeded but EOF failed
    CHECK(!loader.pending() && result.identity==id && *result.value==42);
    // Buffered writing must not change the format. A late failure in
    // progress reporting must also leave the last successful file intact.
    std::vector<std::uint8_t> body(5*1024*1024+123,33);
    auto emit=[&](ArchiveWriter& writer) {
        writer.begin({42,1,body.size()});
        writer.array<std::uint8_t>(body);
        writer.end();
    };
    auto direct=save_atomic(path,info,emit);
    std::uint64_t bytes=0;
    unsigned calls=0;
    auto paced=save_atomic(path,info,emit,{512ULL<<20,[&](auto n) {
        CHECK(n>bytes && n-bytes<=(2u<<20));
        bytes=n;
        ++calls;
    }});
    CHECK(calls>=3 && paced==direct && fs::file_size(path)==bytes);
    THROWS_AS(std::runtime_error,save_atomic(path,SaveInfo{7,456,888},emit,{0,[](auto){
        throw std::runtime_error("abort");
    }}));
    {
        std::ifstream file(path,std::ios::binary);
        ArchiveReader reader(file);
        CHECK(reader.expect(42).bytes==body.size());
        reader.skip();
        reader.finish();
        CHECK(reader.identity()==paced);
    }
    CHECK(fs::remove(path));
}
