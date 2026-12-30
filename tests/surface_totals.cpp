#include "check.hpp"
#include <meridian/surface_totals.hpp>
#include <algorithm>
#include <array>
#include <map>
#include <numeric>
#include <random>
#include <stdexcept>
#include <thread>

using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;

void limits() {
    SurfaceLayout empty({});
    const Cell root{};
    auto zero=empty.measure({});
    CHECK(zero.total()==0 && zero.members(root).empty() && zero.query(root)==CellTotal{});
    THROWS_AS(std::invalid_argument,zero.query({static_cast<Face>(6),0,0,0}));
    THROWS_AS(std::invalid_argument,zero.members({{},29,0,0}));
    THROWS_AS(std::invalid_argument,SurfaceLayout(std::array{Vec{}}));
    const Vec a{1,0,0};
    SurfaceLayout coincident{std::array{a,a,a,a,a}};
    const Cell bin=Cell::locate(a,28);
    CHECK(coincident.anchor(1)==a && coincident.size()==5);
    THROWS_AS(std::out_of_range,coincident.anchor(5));
    THROWS_AS(std::invalid_argument,coincident.measure({}));
    THROWS_AS(std::overflow_error,coincident.measure(std::array<U64,5>{UINT64_MAX,0,0,0,1}));
    const auto max=coincident.measure(std::array<U64,5>{0,0,UINT64_MAX,0,0});
    CHECK(max.total()==UINT64_MAX && max.query(bin)==CellTotal{UINT64_MAX,5,2});
    auto even=coincident.measure(std::array<U64,5>{0,2,0,1,1});
    CHECK(even.query(bin)==CellTotal{4,5,1});
    CHECK(coincident.measure(std::array<U64,5>{}).query(bin)==CellTotal{0,5,0});
    auto ids=even.members(bin);
    CHECK(ids.size()==5 && std::is_sorted(ids.begin(),ids.end()));
    auto split=SurfaceLayout(std::array{a,-a}).measure(std::array<U64,2>{UINT64_MAX-1,1});
    CHECK(split.query(Cell::locate(-a,0)).units==1);
    CHECK(split.query(Cell::locate(a,0)).units==UINT64_MAX-1);
}
void globe() {
    std::vector<Vec> anchors;
    for (int x=-1;x<=1;++x) for (int y=-1;y<=1;++y) for (int z=-1;z<=1;++z)
        if (x || y || z) anchors.push_back({double(x),double(y),double(z)});
    std::mt19937 rnd(7331);
    auto scalar=[&] { return (rnd()+.5)/2147483648.-1.; };
    for (unsigned i=0;i<2500;++i) anchors.push_back({scalar(),scalar(),scalar()});
    std::vector<U64> units;
    for (U32 i=0;i<anchors.size();++i) units.push_back(i%3?rnd()%1000:0);
    auto original=SurfaceLayout(anchors).measure(units);
    auto sites=original.layout();
    const U64 total=std::accumulate(units.begin(),units.end(),U64{});
    CHECK(sites.bytes() && original.bytes() && original.total()==total);
    // Publication uses a shared immutable order. A second field cannot mutate
    // existing prefix sums even when its backing values are changed later.
    auto duplicate=units;
    std::thread reader([shadow=original,total] {
        for (unsigned j=0;j<1000;++j) {
            U64 sum=0;
            for (unsigned face=0;face<6;++face) sum+=shadow.query({static_cast<Face>(face),0,0,0}).units;
            CHECK(sum==total);
        }
    });
    for (unsigned j=0;j<50;++j) {
        duplicate[j]+=100;
        CHECK(sites.measure(duplicate).total()==total+100*(j+1));
    }
    reader.join();
    for (std::uint8_t depth=0;depth<=28;++depth) {
        std::map<U64,std::vector<U32>> reference;
        for (U32 i=0;i<sites.size();++i)
            reference[Cell::locate(sites.anchor(i),depth).key()].push_back(i);
        U64 sum=0;
        for (auto& [key,expected]:reference) {
            const Cell cell=Cell::from_key(key);
            const auto stat=original.query(cell);
            const auto members=original.members(cell);
            auto sorted=std::vector<U32>(members.begin(),members.end());
            std::sort(sorted.begin(),sorted.end());
            CHECK(sorted==expected && stat.sources==expected.size());
            U64 amount=0;
            for (auto index:expected) amount+=units[index];
            CHECK(stat.units==amount);
            CHECK(std::binary_search(sorted.begin(),sorted.end(),stat.representative));
            CHECK(!amount || units[stat.representative]);
            sum+=stat.units;
            if (depth==28) continue;
            U64 expanded=0;
            U32 count=0;
            for (auto child:cell.children()) {
                auto below=original.query(child);
                expanded+=below.units;
                count+=below.sources;
            }
            CHECK(expanded==amount && count==stat.sources);
        }
        CHECK(sum==total);
    }
}
int main() { limits(); globe(); }
