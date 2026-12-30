#include "check.hpp"
#include <meridian/site_grid.hpp>
#include <array>
#include <algorithm>
#include <map>
#include <random>
#include <sstream>
using namespace meridian;
using U64=std::uint64_t;
using U32=std::uint32_t;
using Error=PlacementError;
void verify(const SiteGrid& g) {
    std::ostringstream os(std::ios::binary);
    ArchiveWriter out(os,{1,2,3});
    g.write(out,1);
    out.finish();
    std::istringstream stream(os.str(),std::ios::binary);
    ArchiveReader r(stream);
    auto copy=SiteGrid::read(r,1);
    r.finish();
    CHECK(copy.snapshot()==g.snapshot() && copy.pages()==g.pages() && copy.occupied()==g.occupied());
}
void exercise() {
    SiteGrid g;
    constexpr Plot first{1,-1,-1,2,2},second{2,1,-1,2,2},upper{3,-1,-1,2,2,1};
    const std::array start{second,upper,first};
    CHECK(g.preview(start).accepted());
    CHECK(!g.size() && !g.pages() && !g.occupied());
    CHECK(g.apply(start).accepted());
    CHECK(g.pages()==8 && g.occupied()==12 && g.size()==3);
    CHECK(g.owner(0,0)==1 && g.owner(0,0,1)==3 && g.owner(-2,-2)==0);
    auto previous=g.snapshot();
    auto conflict=g.apply(std::array{Plot{9,-99,0,104,1}},std::array<U64,1>{1});
    CHECK(conflict.error==Error::occupied && conflict.occupant==2 && conflict.x==1 && conflict.y==0);
    CHECK(g.snapshot()==previous && g.owner(-1,-1)==1 && !g.owner(-3,0));
    CHECK(g.apply(std::array{Plot{1,1,-1,2,2},Plot{2,-1,-1,2,2}},std::array<U64,2>{2,1}).accepted());
    CHECK(g.owner(1,0)==1 && g.owner(-1,-1)==2);
    CHECK(g.apply(std::array{Plot{4,INT32_MAX,INT32_MAX,1,1},Plot{5,INT32_MIN,INT32_MIN,1,1}}).accepted());
    CHECK(g.owner(INT32_MIN,INT32_MIN)==5 && g.owner(INT32_MAX,INT32_MAX)==4);
    CHECK(g.apply(std::array{Plot{6,INT32_MAX,1,2,1}}).error==Error::invalid);
    CHECK(g.apply(std::array{first}).error==Error::duplicate);
    CHECK(g.apply({},std::array<U64,1>{7}).error==Error::missing);
    CHECK(g.apply({},std::array<U64,2>{1,1}).error==Error::duplicate);
    verify(g);
    CHECK(g.apply({},std::array<U64,5>{1,2,3,4,5}).accepted());
    CHECK(!g.pages() && !g.occupied() && !g.size());
    SiteGrid small({10,1,2});
    CHECK(small.apply(std::array{first}).error==Error::capacity);
    CHECK(small.apply(std::array{Plot{1,0,0,2,2}}).accepted());
    CHECK(small.apply(std::array{Plot{1,1024,-32,2,5}},std::array<U64,1>{1}).accepted());
    CHECK(small.pages()==1 && small.occupied()==10);
    CHECK(small.apply(std::array{Plot{2,1024,100,1,1}}).error==Error::capacity);
}
void random_check() {
    SiteGrid g;
    std::mt19937 r(33);
    auto rand_int=[&](U32 n){return static_cast<U32>(r()%n);};
    std::map<std::tuple<int,int,int>,U64> tiles;
    for (U64 step=1;step<=1500;++step) {
        if (rand_int(4)==0 && g.size()) {
            auto data=g.snapshot();
            auto id=data[rand_int(static_cast<U32>(data.size()))].id;
            CHECK(g.apply({},std::array{id}).accepted());
            std::erase_if(tiles,[&](auto& item){return item.second==id;});
        } else {
            Plot lot{step,static_cast<int>(rand_int(201))-100,static_cast<int>(rand_int(201))-100,
                rand_int(14)+1,rand_int(10)+1,static_cast<int>(rand_int(3))-1};
            std::vector<std::tuple<int,int,int>> area;
            bool clear=true;
            for (int i=lot.x;i<lot.x+static_cast<int>(lot.width);++i)
                for (int j=lot.y;j<lot.y+static_cast<int>(lot.height);++j) {
                    area.emplace_back(i,j,lot.layer);
                    if (tiles.contains(area.back())) clear=false;
                }
            CHECK(g.preview(std::array{lot}).accepted()==clear);
            CHECK(g.apply(std::array{lot}).accepted()==clear);
            if (clear) for (auto& t:area) tiles.emplace(t,step);
        }
        CHECK(g.occupied()==tiles.size());
    }
    for (auto& [pos,id]:tiles) {
        auto [x,y,z]=pos;
        CHECK(g.owner(x,y,z)==id && g.find(id)->layer==z);
    }
    verify(g);
}
int main() { exercise(); random_check(); }
