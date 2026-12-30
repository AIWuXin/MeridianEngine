#include "check.hpp"
#include <meridian/journal.hpp>
#include <array>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace meridian;
namespace fs = std::filesystem;
constexpr SaveInfo schema{9,155,301};

std::string encode(const Journal& log) {
    std::ostringstream output(std::ios::binary);
    ArchiveWriter writer(output,log.header());
    log.write(writer);
    writer.finish();
    return output.str();
}
Journal decode(const std::string& bytes,ArchiveId base,Tick duration = 100,
               std::uint32_t count = 16) {
    std::istringstream input(bytes,std::ios::binary);
    ArchiveReader reader(input);
    return Journal::read(reader,base,duration,count);
}
ArchiveId make_base(std::uint32_t value) {
    std::ostringstream os(std::ios::binary);
    ArchiveWriter writer(os,schema);
    CHECK(writer.info()==schema);
    writer.begin({2,1,4});
    writer.integer(value);
    writer.end();
    THROWS_AS(ArchiveError,writer.identity());
    writer.finish();
    std::istringstream input(os.str(),std::ios::binary);
    ArchiveReader reader(input);
    CHECK(reader.expect(2).bytes==4);
    CHECK(reader.integer<std::uint32_t>()==value);
    reader.end();
    THROWS_AS(ArchiveError,reader.identity());
    reader.finish();
    CHECK(writer.identity()==reader.identity());
    return reader.identity();
}
void intervals() {
    const auto base=make_base(44);
    Journal j(base);
    CHECK(j.commands().empty() && j.end_tick()==301);
    CHECK(decode(encode(j),base,0,0).base()==base);
    CHECK(!j.commit(300,{}));
    CHECK(j.commit(301,{}));
    CHECK(!j.commit(310,std::array{Event{300,0,0,0,0}}));
    CHECK(!j.commit(310,std::array{Event{310,0,0,0,0}}));
    constexpr Event first{301,0,0,0,42}, second{301,0,0,1,33}, last{305,2,22,34,99};
    CHECK(!j.commit(306,std::array{first,last,second}));
    CHECK(!j.commit(306,std::array{first,second,Event{301,0,0,1,99}}));
    CHECK(j.end_tick()==301 && j.commands().empty());
    CHECK(j.commit(302,std::array{first,second}));
    CHECK(!j.commit(310,std::array{first}));
    CHECK(!j.commit(310,j.commands()));
    CHECK(j.commit(305,{}));
    CHECK(j.commit(306,std::array{last}));
    CHECK(j.commit(350,{}));
    CHECK(j.commands().size()==3);
    const auto data=encode(j);
    auto restored=decode(data,base,49,3);
    CHECK(encode(restored)==data);
    CHECK(restored.header()==j.header() && restored.commands()[1].payload==33);
    THROWS_AS(ArchiveError,decode(data,make_base(45)));
    auto wrong=base; ++wrong.info.content;
    THROWS_AS(ArchiveError,decode(data,wrong));
    wrong=base; --wrong.info.tick;
    THROWS_AS(ArchiveError,decode(data,wrong));
    THROWS_AS(ArchiveError,decode(data,base,48));
    THROWS_AS(ArchiveError,decode(data,base,49,2));
    THROWS_AS(ArchiveError,decode(data+"!",base));
    for (std::size_t i=0;i<data.size();++i) {
        THROWS_AS(ArchiveError,decode(data.substr(0,i),base));
        auto mutated=data; mutated[i]^=1;
        THROWS_AS(ArchiveError,decode(mutated,base));
    }
    std::ostringstream os(std::ios::binary);
    ArchiveWriter writer(os,base.info);
    THROWS_AS(ArchiveError,j.write(writer));
    Journal far({{0,0,UINT64_MAX-1},1});
    CHECK(far.commit(UINT64_MAX,std::array{Event{UINT64_MAX-1,0,0,0,0}}));
    CHECK(decode(encode(far),far.base(),1,1).end_tick()==UINT64_MAX);
}
ArchiveId verify(const fs::path& path) {
    std::ifstream input(path,std::ios::binary);
    ArchiveReader reader(input);
    while(reader.next()) reader.skip();
    return reader.identity();
}
void worker() {
    AsyncSaver saver;
    const auto path=fs::current_path()/"journal-test.bin";
    CHECK(!fs::exists(path));
    CHECK(!saver.pending() && !saver.ready());
    THROWS_AS(std::logic_error,saver.join());
    THROWS_AS(std::invalid_argument,saver.submit(path,schema,{}));
    std::promise<void> gate;
    auto wait=gate.get_future().share();
    CHECK(saver.submit(path,schema,[wait](auto&){wait.wait();}));
    CHECK(saver.pending() && !saver.ready());
    CHECK(!saver.submit(path,schema,[](auto&){}));
    gate.set_value();
    const auto file=saver.join();
    CHECK(verify(path)==file && file.info==schema);
    CHECK(!saver.pending() && !saver.ready());
    CHECK(saver.submit(path,schema,[](ArchiveWriter& out){
        out.begin({3,1,5});
        out.integer<std::uint32_t>(42);
    }));
    THROWS_AS(ArchiveError,saver.join());
    CHECK(verify(path)==file && !saver.pending());
    Journal log(file);
    CHECK(log.commit(302,std::array{Event{301,0,0,0,3}}));
    CHECK(saver.submit(path,log.header(),[snapshot=log](auto& out){snapshot.write(out);}));
    CHECK(log.commit(303,{}));
    const auto final=saver.join();
    CHECK(verify(path)==final && final.info.tick==302);
    CHECK(fs::remove(path));
}
int main() {
    intervals();
    worker();
}
