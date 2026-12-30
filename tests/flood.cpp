#include "check.hpp"
#include <meridian/flood.hpp>
#include <algorithm>
#include <array>
#include <numeric>
#include <random>
#include <stdexcept>

namespace {
using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;
using Heights=std::vector<Elevation>;
using Ids=std::vector<CellIndex>;

void topology() {
    for (std::uint8_t l=0;l<=6;++l) {
        const auto m=Lattice::globe(l);
        for (CellIndex i=0;i<m.size();++i) {
            const auto c=m.cell(i);
            CHECK(m.index(c)==i);
            auto adjacent=m.neighbors(i);
            for (unsigned s=0;s<4;++s) {
                CHECK(m.cell(adjacent[s])==c.adjacent(static_cast<Side>(s)));
                const auto back=m.neighbors(adjacent[s]);
                CHECK(std::count(back.begin(),back.end(),i)==1);
            }
            std::sort(adjacent.begin(),adjacent.end());
            CHECK(std::adjacent_find(adjacent.begin(),adjacent.end())==adjacent.end());
        }
    }
    const auto largest=Lattice::globe(14);
    CHECK(largest.size()==1'610'612'736);
    CHECK(largest.index(largest.cell(largest.size()-1))==largest.size()-1);
    auto patch=Lattice::rectangle(4,2);
    CHECK(patch.index(2,1)==6 && !patch.spherical());
    CHECK((patch.neighbors(0)==std::array<CellIndex,4>{no_cell,1,no_cell,4}));
    CHECK((patch.neighbors(7)==std::array<CellIndex,4>{6,no_cell,3,no_cell}));
    THROWS_AS(std::out_of_range,patch.neighbors(8));
    THROWS_AS(std::out_of_range,patch.index(4,0));
    THROWS_AS(std::out_of_range,patch.cell(0));
    THROWS_AS(std::invalid_argument,largest.index(Cell{}));
    THROWS_AS(std::invalid_argument,Lattice::rectangle(0,3));
    THROWS_AS(std::invalid_argument,Lattice::rectangle(UINT32_MAX,2));
    THROWS_AS(std::invalid_argument,Lattice::globe(15));
}
void basin() {
    const auto grid=Lattice::rectangle(7,1);
    const Heights bed{INT32_MIN,0,5,-4,-1,8,2};
    const Ids sources{0,0};
    const std::array gates{Sill{2,3,7},Sill{6,5,sealed}};
    const FloodMap f(grid,bed,sources,gates);
    CHECK(f.threshold(0)==INT32_MIN && f.wet(0,INT32_MIN));
    CHECK(f.threshold(2)==5 && f.threshold(3)==7 && !f.wet(3,6));
    CHECK(f.wet(3,7) && f.wet(4,7) && !f.wet(5,7));
    CHECK(f.threshold(6)==sealed && !f.wet(6,INT32_MAX));
    CHECK(f.connected(10).size()==6 && f.changes(5,7).size()==2);
    CHECK(f.changes(7,5)[0]==3 && f.changes(6,6).empty());
    CHECK(f.downstream(6)==no_cell);
    const std::vector<U64> w{1,2,3,4,5,6,7};
    CHECK((f.accumulate(w)==std::vector<U64>{21,20,18,15,11,6,7}));
    auto large=w;
    large[0]=UINT64_MAX;
    THROWS_AS(std::overflow_error,f.accumulate(large));
    THROWS_AS(std::invalid_argument,f.accumulate({}));
    CHECK(FloodMap(grid,bed,{}).connected(sealed).empty());
    THROWS_AS(std::invalid_argument,FloodMap(grid,{},sources));
    THROWS_AS(std::invalid_argument,FloodMap(grid,bed,Ids{7}));
    THROWS_AS(std::invalid_argument,FloodMap(grid,bed,sources,std::array{Sill{4,0,0}}));
    THROWS_AS(std::invalid_argument,FloodMap(grid,bed,sources,std::array{Sill{2,1,4},Sill{1,2,6}}));
    auto shut=bed;
    shut[2]=sealed;
    CHECK(!FloodMap(grid,shut,sources).wet(3,100));
    THROWS_AS(std::invalid_argument,FloodMap(grid,shut,Ids{2}));
    // A tall direct gate cannot win over a lower, longer bypass.
    const auto ring=Lattice::rectangle(2,2);
    FloodMap bypass(ring,Heights{0,-2,2,1},sources,std::array{Sill{0,1,20}});
    CHECK(bypass.threshold(1)==2 && bypass.downstream(1)==3);
}
void differential(const Lattice& grid,std::mt19937& rng) {
    const auto count=grid.size();
    Heights bed(count);
    std::vector<Sill> gates;
    for (CellIndex i=0;i<count;++i) {
        bed[i]=rng()%15==0?sealed:static_cast<Elevation>(rng()%13)-6;
        for (auto j:grid.neighbors(i))
            if (j>i && j!=no_cell && rng()%11==0)
                gates.push_back({i,j,rng()%3?static_cast<Elevation>(rng()%10):sealed});
    }
    Ids outlets{count/3,count-1,0};
    for (auto i:outlets) bed[i]=-4;
    const FloodMap f(grid,bed,outlets,gates);
    std::reverse(gates.begin(),gates.end());
    std::reverse(outlets.begin(),outlets.end());
    for (auto& gate:gates) std::swap(gate.a,gate.b);
    const FloodMap reverse(grid,bed,outlets,gates);
    std::vector<U64> weights(count);
    std::iota(weights.begin(),weights.end(),U64{1});
    auto sums=f.accumulate(weights);
    std::vector<U64> oracle(count);
    for (CellIndex i=0;i<count;++i) {
        CHECK(f.threshold(i)==reverse.threshold(i) && f.downstream(i)==reverse.downstream(i));
        auto j=i;
        for (U32 steps=0;;++steps) {
            CHECK(steps<count);
            oracle[j]+=weights[i];
            auto k=f.downstream(j);
            if (k==no_cell || k==j) break;
            auto adj=grid.neighbors(j);
            CHECK(std::find(adj.begin(),adj.end(),k)!=adj.end());
            CHECK(f.threshold(k)<=f.threshold(j));
            j=k;
        }
    }
    CHECK(oracle==sums);
    std::vector<std::uint8_t> current(count);
    for (Elevation h=-8;h<12;++h) {
        // Independent BFS at each level, without using spill thresholds.
        std::vector<std::uint8_t> seen(count);
        Ids q;
        for (auto i:outlets) if (bed[i]<=h) { seen[i]=1; q.push_back(i); }
        for (std::size_t k=0;k<q.size();++k) {
            const auto i=q[k];
            for (auto j:grid.neighbors(i)) {
                if (j==no_cell || seen[j] || bed[j]>h) continue;
                bool closed=false;
                for (auto [a,b,crest]:gates)
                    if (((a==i && b==j)||(b==i && a==j)) && crest>h) closed=true;
                if (closed) continue;
                q.push_back(j); seen[j]=1;
            }
        }
        for (auto i:f.changes(h-1,h)) {
            CHECK(!current[i]);
            current[i]=1;
        }
        CHECK(current==seen && q.size()==f.connected(h).size());
        for (CellIndex i=0;i<count;++i) CHECK(bool(seen[i])==f.wet(i,h));
    }
    for (Elevation h=10;h>=-8;--h) {
        for (auto i:f.changes(h+1,h)) {
            CHECK(current[i]);
            current[i]=0;
        }
        for (CellIndex i=0;i<count;++i) CHECK(bool(current[i])==f.wet(i,h));
    }
}
} // namespace

int main() {
    topology();
    basin();
    std::mt19937 rng(0x6723);
    for (int i=0;i<40;++i) {
        differential(Lattice::globe(static_cast<std::uint8_t>(i%4)),rng);
        differential(Lattice::rectangle(9,7),rng);
    }
}
