#include "check.hpp"
#include <meridian/pixels.hpp>
#include <stdexcept>
#include <algorithm>
#include <random>
#include <tuple>
#include <limits>

using namespace meridian::pixels;
void selection() {
    const std::array<std::uint8_t,8> ink{1,1,2,clear,1,1,clear,clear};
    std::array<Palette,1> colors{};
    colors[0][1]=rgba(0xffffff);
    colors[0][2]=rgba(0x80ff10,128);
    AtlasView atlas{4,2,ink,colors};
    Batch b;
    Region left{{0,0,2,2},0,0},right{{2,0,2,2},0,0};
    b.begin(32,32);
    CHECK(b.add({right,{2,2,7},1.3f,1.4f,2,2,0,1,true,43}));
    CHECK(b.add({left,{1,8,8},1,1,2,2,0,1,true,42}));
    CHECK(b.add({left,{7,9,2},1,1,2,2}));
    CHECK(b.pick(1,1,atlas)->token==43);
    CHECK(b.pick(1,1,atlas,.75f)->token==42);
    CHECK(b.pick(3,1,atlas)->token==42);
    CHECK(!b.pick(5,1,atlas) && !b.pick(99,99,atlas));
    CHECK(b.finish().size()==3 && b.pick(1,1,atlas)->token==43);
    CHECK(b.add({left,{2,2,7},1,1,2,2,0,1,true,44}));
    CHECK(b.pick(1,1,atlas)->token==44);
    b.begin(32,32);
    CHECK(b.add({right,{1,9,1},0,0,.5f,.5f,0,1,true,77}));
    CHECK(!b.pick(0,0,atlas,.13f));
    CHECK(b.pick(0,0,atlas,.12f)->token==77);
    THROWS_AS(std::invalid_argument,b.pick(0,0,atlas,0));
    b.begin(32,32);
    for(unsigned i=0;i<256;++i)
        CHECK(b.add({left,{5,static_cast<int>(i%8),i},2,2,1,1,0,1,true,i+1}));
    CHECK(b.finish().size()==256 && b.pick(2,2,atlas)->token==256);
}
void focused() {
    const std::array<std::uint8_t,1> color{0};
    const std::array<Palette,1> solid{Palette{rgba(0x123456)}};
    AtlasView atlas{1,1,color,solid};
    const Region tile{{0,0,1,1},0,0};
    Batch b;
    b.begin(64,64);
    const Cutaway cut{{3,10,6},32,32,10,20,2,.05f};
    CHECK(cut.valid() && !cut.covers(cut.after));
    CHECK(cut.covers({4,-100,0}) && cut.covers({3,10,7}) && !cut.covers({3,10,5}));
    CHECK(cut.opacity(32.5f,32.5f)==.05f && cut.opacity(63.5f,63.5f)==1.f);
    CHECK(cut.opacity(45.5f,33.5f)==cut.opacity(44.5f,32.5f));
    CHECK(b.finish(cut).first==0);
    for (auto x:{-1.f,0.f,std::numeric_limits<float>::quiet_NaN(),
            std::numeric_limits<float>::infinity()}) {
        auto m=cut;
        m.cell=x;
        THROWS_AS(std::invalid_argument,b.finish(m));
        m=cut;
        m.outer=x;
        THROWS_AS(std::invalid_argument,b.finish(m));
    }
    for (auto i:{7u,6u,6u})
        CHECK(b.add({tile,{3,10,i},0,0,64,64,0,1,true,static_cast<unsigned>(b.visible())+1}));
    const auto pass=b.finish(cut);
    CHECK(pass.first==2 && pass.instances.size()==3);
    CHECK(b.pick(32,32,atlas)->token==3 && b.pick(32,32,atlas,.01f)->token==1);
    CHECK(b.pick(32,32,atlas,.01f)->alpha==cut.minimum);
    CHECK(b.pick(59,32,atlas)->token==1);
    CHECK(b.finish().size()==3 && b.pick(32,32,atlas)->token==1);
    CHECK(b.finish(cut).first==2);
    CHECK(!b.add({tile,{1,0,0},-2,0}));
    CHECK(b.pick(32,32,atlas)->token==1);
    // Both scatter sorting paths must count the boundary in sorted order.
    for (bool monotone:{false,true}) {
        b.begin(64,64);
        for (unsigned i=0;i<4096;++i) {
            const auto id=monotone?i:4095-i;
            CHECK(b.add({tile,{3,static_cast<int>(id%2),id},0,0,64,64,0,1,true,id+1}));
        }
        auto m=cut;
        m.after={3,0,2048};
        CHECK(b.finish(m).first==1025);
        CHECK(b.pick(32,32,atlas)->token==2049);
        CHECK(b.pick(1,1,atlas)->token==4096);
    }
}
int main() {
    selection();
    focused();
    Batch batch;
    batch.begin(320,200);
    Region house{{0,0,32,16},16,16};
    CHECK(batch.add({house,{1,1,9},50.4f,50.4f,2,2}));
    CHECK(batch.add({house,{0,100,2},30,48,2,2}));
    CHECK(batch.add({house,{1,1,8},42,49,2,2}));
    CHECK(!batch.add({house,{1,1,10},-32,20,2,2}));
    CHECK(!batch.add({house,{1,1,11},352,50,2,2}));
    CHECK(batch.visible() == 3 && batch.submitted() == 5);
    auto sorted = batch.finish();
    CHECK(sorted[0].x == -2 && sorted[1].x == 10 && sorted[2].x == 18);
    CHECK(batch.finish()[2].y == 18);
    THROWS_AS(std::invalid_argument,batch.add({house,{0,0,1},0,0,0,0}));
    CHECK(batch.add({house,{1,0,7},99,21}));
    CHECK(batch.finish()[1].x == 83);
    CHECK(rgba(0x010203) == 0xff030201u);
    std::mt19937 gen(103);
    for (int style = 0; style < 12; ++style) {
        batch.begin(320,200);
        std::vector<std::tuple<unsigned,int,std::uint64_t,unsigned>> ref;
        for (unsigned i=0; i<10000; ++i) {
            int d = (static_cast<int>(gen()%150)-75)*256;
            if (style==1) d = static_cast<int>(gen());
            unsigned layer = style==2 ? gen()%4 : 0;
            std::uint64_t id = style==3 ? gen()%45 : i/2;
            if (style==4) {
                layer=UINT32_MAX-static_cast<unsigned>(gen()%4);
                d=INT32_MIN+static_cast<int>(gen()%16384);
                id=UINT64_MAX-gen()%137;
            } else if (style==5) {
                layer=static_cast<unsigned>(gen());
                id=(std::uint64_t{gen()}<<32)|gen();
            } else if (style==6) {
                d=i%3==0?INT32_MIN:i%3==1?0:INT32_MAX;
                id=gen()%64;
                layer=gen()%4;
            } else if (style==7) {
                layer=1;
                d=INT32_MAX;
                id=gen()%2;
            } else if (style>=8) {
                layer=gen()%5;
                d=static_cast<int>(gen()%270000)-135000;
                auto high=std::uint64_t{gen()%8u}<<61;
                if (style==8) id=high|(gen()%80000);
                if (style==9) id=high|0x0112358132134000ull|(gen()%4096);
                if (style==10) id=high;
                if (style==11) id=UINT64_C(0xa000000000000000)|(std::uint64_t{gen()%8}<<45)|(gen()%70);
            }
            CHECK(batch.add({house,{layer,d,id},100,40,1,1,i}));
            ref.emplace_back(layer,d,id,i);
            if (i==4999 || i==9999) {
                std::sort(ref.begin(),ref.end());
                auto result = batch.finish();
                for (unsigned j=0; j<=i; ++j)
                    CHECK(result[j].palette == std::get<3>(ref[j]));
            }
        }
    }
}
