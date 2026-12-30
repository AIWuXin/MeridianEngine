#include "check.hpp"
#include "../labs/marks.hpp"
#include <sstream>

using namespace lab::marks;
using namespace meridian;
using namespace meridian::planet;
namespace {
std::string encode(const SurfaceLayer& layer) {
    std::ostringstream buffer(std::ios::binary);
    ArchiveWriter w(buffer,schema,ArchivePacking::compact);
    write(w,layer);
    w.finish();
    return buffer.str();
}
void history() {
    Board board;
    TileBudget budget;
    budget.max_level=20;
    TileStream stream(budget,4096,0,[](Cell,std::span<std::uint8_t>){});
    const auto restore=[&](const std::string& file) {
        std::istringstream buffer(file,std::ios::binary);
        ArchiveReader reader(buffer,limits);
        board.read(stream,reader);
    };
    std::array<std::uint8_t,4096> data{};
    const Vec corner{1,1,1};
    board.toggle(stream);
    CHECK(board.active() && !board.dirty());
    auto original=encode(board.current());
    CHECK(board.place(stream,corner,.085));
    CHECK(!board.place(stream,corner,.085));
    CHECK(board.dirty());
    const auto high=board.current();
    board.saved();
    auto large=encode(high);
    auto test=[&](std::uint8_t ink) {
        for (auto face:{Face::px,Face::py,Face::pz}) {
            Cell root{face,0,0,0};
            auto best=root;
            for (U32 i=0;i<20;++i) {
                double score=-1.;
                for (auto c:best.children()) if (dot(c.sample(),corner)>score) {
                    score=dot(c.sample(),corner);
                    best=c;
                }
            }
            data.fill(12);
            board.apply(best,data);
            for (auto item:data) CHECK(item==ink);
        }
    };
    test(7);
    board.ink=2;
    CHECK(board.place(stream,corner,.002));
    CHECK(board.place(stream,corner,.0001,true));
    test(12);
    CHECK(high.at(corner)==1 && board.dirty());
    CHECK(board.travel(stream,false));
    test(5);
    CHECK(board.travel(stream,false) && !board.dirty());
    CHECK(board.travel(stream,true));
    test(5);
    board.toggle(stream);
    CHECK(!board.active());
    test(12);
    board.toggle(stream);
    test(5);
    auto current=encode(board.current());
    for (auto bad:{large+"x",large.substr(0,large.size()/2)}) {
        THROWS_AS(std::runtime_error,restore(bad));
        CHECK(encode(board.current())==current && board.dirty());
    }
    restore(large);
    CHECK(!board.dirty() && encode(board.current())==large);
    CHECK(!board.travel(stream,false) && !board.travel(stream,true));
    test(7);
    restore(original);
    CHECK(!board.dirty() && !board.current().runs());
    test(12);
    for (U32 i=0;i<72;++i) {
        board.ink=i%2+1;
        CHECK(board.place(stream,corner,.12));
    }
    for (U32 i=0;i<64;++i) CHECK(board.travel(stream,false));
    CHECK(!board.travel(stream,false));
    board.ink=3;
    CHECK(board.place(stream,corner,.12));
    CHECK(!board.travel(stream,true));
    data.fill(9);
    board.apply({Face::px,0,0,0},data);
    CHECK(std::count(data.begin(),data.end(),1)>1 && std::count(data.begin(),data.end(),9)>1);
}
}
int main() {
    history();
}
