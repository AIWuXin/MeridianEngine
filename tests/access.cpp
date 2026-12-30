#include "check.hpp"
#include "access_oracle.hpp"
#include <algorithm>
#include <array>
#include <numeric>
#include <random>
#include <stdexcept>
#include <tuple>

namespace {
using namespace meridian::planet;
using namespace access_test;

U64 cost(const AccessMap& map,const Ids& walk) {
    CHECK(!walk.empty() && walk.size()<=map.grid().size());
    U64 sum=0;
    for (std::size_t k=1;k<walk.size();++k) {
        auto i=walk[k-1],j=walk[k];
        auto neighbors=map.grid().neighbors(i);
        CHECK(std::count(neighbors.begin(),neighbors.end(),j)==1);
        CHECK(map.cells()[i].effort && map.cells()[j].effort);
        sum+=link_cost(map.cells()[i],map.cells()[j]);
    }
    return sum;
}
void inspect(const AccessMap& map,const Cells& input) {
    CHECK(std::ranges::equal(map.cells(),input));
    CHECK(std::ranges::equal(map.labels(),oracle(map.grid(),input)));
    Ids route;
    for (CellIndex i=0;i<map.grid().size();++i) {
        const auto answer=map.labels()[i];
        if (!answer.reachable()) { CHECK(!map.path(i,route) && route.empty()); continue; }
        CHECK(map.path(i,route));
        CHECK(route.front()==i && route.back()==answer.terminal && cost(map,route)==answer.cost);
    }
    std::vector<Corridor> edges;
    map.corridors(edges);
    for (std::size_t k=0;k<edges.size();++k) {
        auto c=edges[k];
        if (k) CHECK(std::tie(edges[k-1].a,edges[k-1].b)<std::tie(c.a,c.b));
        CHECK(c.a<c.b && map.path(c,route) && route.front()==c.a && route.back()==c.b);
        CHECK(cost(map,route)==c.cost);
        ++c.cost;
        CHECK(!map.path(c,route) && route.empty());
    }
}
void differential(Lattice grid,std::mt19937& rng) {
    auto value=[&]() {
        const auto k=rng()%20;
        return TravelCell{k==19?UINT32_MAX:k<4?0u:static_cast<std::uint32_t>(k-3),rng()%11==0};
    };
    Cells cells(grid.size());
    for (auto& c:cells) c=value();
    AccessMap map(grid,cells);
    CHECK(map.affected().empty());
    inspect(map,cells);
    Ids indices(grid.size());
    std::iota(indices.begin(),indices.end(),0u);
    for (unsigned pass=0;pass<120;++pass) {
        const auto before=Answers(map.labels().begin(),map.labels().end());
        std::vector<Corridor> graph;
        map.corridors(graph);
        std::shuffle(indices.begin(),indices.end(),rng);
        const auto n=pass%13==0?grid.size():rng()%9;
        std::vector<TravelEdit> batch;
        for (std::size_t k=0;k<std::min<std::size_t>(n,indices.size());++k) {
            const auto i=indices[k];
            batch.push_back({i,cells[i],value()});
            cells[i]=batch.back().after;
        }
        CHECK(map.apply(batch));
        const auto endpoints=map.changed_terminals();
        CHECK(std::is_sorted(endpoints.begin(),endpoints.end()));
        CHECK(std::adjacent_find(endpoints.begin(),endpoints.end())==endpoints.end());
        auto affected=[&](const Corridor& edge) {
            return std::binary_search(endpoints.begin(),endpoints.end(),edge.a) ||
                   std::binary_search(endpoints.begin(),endpoints.end(),edge.b);
        };
        std::erase_if(graph,affected);
        std::vector<Corridor> patch,full;
        map.affected_corridors(patch);
        CHECK(std::all_of(patch.begin(),patch.end(),affected));
        graph.insert(graph.end(),patch.begin(),patch.end());
        std::sort(graph.begin(),graph.end(),[](auto a,auto b){
            return std::tie(a.a,a.b)<std::tie(b.a,b.b);
        });
        map.corridors(full);
        CHECK(graph==full);
        std::vector<unsigned> marked(cells.size());
        for (auto i:map.affected()) CHECK(i<grid.size() && !marked[i]++);
        for (CellIndex i=0;i<grid.size();++i)
            if (before[i]!=map.labels()[i]) CHECK(marked[i]);
        for (auto e:batch) if (e.before!=e.after) CHECK(marked[e.index]);
        CHECK(map.stats().peak_frontier<=grid.size() && map.stats().expanded<=grid.size());
        inspect(map,cells);
    }
}
void wide_costs() {
    // Cross several aligned blocks and long radix ranges in one frontier.
    // Repeat after repairs with widely separated seed costs. Some labels
    // decrease within the same bucket, others cross to a different one.
    const auto grid=Lattice::rectangle(37,11);
    constexpr std::array<std::uint32_t,14> weights{
        1,2,3,63,64,65,255,256,257,65535,65536,1u<<24,1u<<31,UINT32_MAX};
    Cells input(grid.size());
    for (std::uint32_t i=0;i<grid.size();++i)
        input[i]={weights[(i*7+i/4)%weights.size()],i%61==0};
    AccessMap m(grid,input);
    auto verify=[&] {
        CHECK(std::ranges::equal(m.labels(),oracle(grid,input)));
        CHECK(m.stats().expanded<=grid.size());
    };
    verify();
    for (unsigned round=0;round<50;++round) {
        std::vector<TravelEdit> edits;
        for (CellIndex i=round%13;i<grid.size();i+=13) {
            auto now=TravelCell{weights[(round+i)%weights.size()],(round+i)%79==0};
            edits.push_back({i,input[i],now});
            input[i]=now;
        }
        CHECK(m.apply(edits));
        verify();
    }
    // Long distances must not turn into repeated linear scans over empty
    // buckets. Check tie handling where fronts meet after 2^40 ticks.
    const auto row=Lattice::rectangle(1025,1);
    input.assign(row.size(),{UINT32_MAX,false});
    input[0].terminal=input.back().terminal=true;
    AccessMap road(row,input);
    CHECK(road.labels()[512]==Access{512ULL*UINT32_MAX,0,511});
    CHECK(road.apply(std::array{TravelEdit{0,input[0],{0,false}}}));
    CHECK(road.labels()[1]==Access{1023ULL*UINT32_MAX,1024,2});
    CHECK(road.apply(std::array{TravelEdit{0,{0,false},input[0]}}));
    CHECK(road.labels()[512]==Access{512ULL*UINT32_MAX,0,511});
}
void line() {
    auto grid=Lattice::rectangle(11,1);
    Cells cells(11);
    cells[0].terminal=cells[10].terminal=true;
    AccessMap map(grid,cells);
    CHECK(map.labels()[5]==(Access{5,0,4}));
    std::vector<Corridor> links;
    map.corridors(links);
    CHECK(links.size()==1 && links.front()==(Corridor{0,10,5,6,10}));
    Ids path;
    CHECK(map.apply(std::array{TravelEdit{2,{},TravelCell{0}}}));
    CHECK(!map.path(links[0],path));
    CHECK(map.labels()[3].terminal==10 && !map.labels()[2].reachable());
    CHECK(map.stats().invalidated==4 && map.affected().size()==4);
    const auto touched=Ids(map.affected().begin(),map.affected().end());
    auto open=TravelEdit{2,{0},{}};
    CHECK(!map.apply(std::array{open,open}));
    CHECK(!map.apply(std::array{open,TravelEdit{0,{},TravelCell{0}}}));
    CHECK(!map.apply(std::array{TravelEdit{no_cell,{},{}}}));
    CHECK(map.cells()[2].effort==0 && std::ranges::equal(touched,map.affected()));
    CHECK(map.apply(std::array{open}) && map.path(links.front(),path));
    CHECK(map.apply(std::array{TravelEdit{5,{},TravelCell{1,true}}}));
    CHECK(map.labels()[6]==(Access{1,5,5}));
    CHECK(map.apply(std::array{TravelEdit{5,{1,true},{0,true}}}));
    CHECK(!map.labels()[5].reachable());
    CHECK(map.apply({}) && map.affected().empty());
    CHECK(!map.path(no_cell,path));
    CHECK(!map.path(Corridor{0,1,2,no_cell,88},path));
    THROWS_AS(std::invalid_argument,AccessMap(grid,Cells(1)));
}
} // namespace

int main() {
    line();
    wide_costs();
    std::mt19937 rng(489216);
    differential(Lattice::rectangle(1,1),rng);
    differential(Lattice::rectangle(13,9),rng);
    differential(Lattice::globe(0),rng);
    differential(Lattice::globe(2),rng);
}
