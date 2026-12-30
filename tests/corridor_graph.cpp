#include "check.hpp"
#include <meridian/corridor_graph.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <stdexcept>

using namespace meridian::planet;

static void linear() {
    const auto grid=Lattice::rectangle(8,1);
    AccessMap field(grid,{{1,true},{3},{7},{1,true},{1},{0},{1},{0,true}});
    // Id order differs from geographical order. Two stops share a terminal.
    constexpr std::array<CellIndex,7> stops{3,0,1,0,4,6,7};
    CorridorGraph graph(field,stops);
    CHECK(graph.stops().size()==7 && graph.segments().size()==4);
    CHECK(graph.hub(0)==0 && graph.hub(1)==1 && graph.hub(2)==1);
    CHECK(graph.hub(3)==1 && graph.hub(4)==0 && graph.hub(5)==no_stop && graph.hub(6)==no_stop);
    CHECK(graph.segments()[0]==Segment{1,0,SegmentKind::crossing,11});
    CHECK(graph.segments()[1]==Segment{2,1,SegmentKind::feeder,2});
    CHECK(graph.segments()[2]==Segment{3,1,SegmentKind::feeder,0});
    CHECK(graph.segments()[3]==Segment{4,0,SegmentKind::feeder,1});
    constexpr std::array<Waypoint,4> trace{{{0,0},{1,2},{2,7},{3,11}}};
    CHECK(std::ranges::equal(graph.trace(0),trace));
    auto p=graph.position(0,.5);
    CHECK(p.a==1 && p.b==2 && std::abs(p.fraction-.7)<1e-12);
    CHECK(graph.position(0,0).a==0 && graph.position(0,1).b==3);
    CHECK(graph.position(2,.7).a==0 && graph.position(2,.7).b==0);
    CHECK(graph.samples()==9 && graph.storage_bytes()>=9*sizeof(Waypoint));
    THROWS_AS(std::out_of_range,graph.hub(no_stop));
    THROWS_AS(std::out_of_range,graph.trace(4));
    THROWS_AS(std::invalid_argument,graph.position(0,1.01));
    THROWS_AS(std::invalid_argument,graph.position(0,-1));
    THROWS_AS(std::invalid_argument,graph.position(0,std::numeric_limits<double>::quiet_NaN()));
    THROWS_AS(std::length_error,CorridorGraph(field,stops,8));
    THROWS_AS(std::out_of_range,CorridorGraph(field,std::array{8u}));
    THROWS_AS(std::invalid_argument,CorridorGraph(field,std::array{3u}));
    CHECK(field.apply(std::array{TravelEdit{2,{7},{0}}}));
    CorridorGraph next(field,stops);
    CHECK(next.segments().size()==3 && std::ranges::equal(graph.trace(0),trace));
    AccessMap none(grid,std::vector<TravelCell>(8));
    CHECK(CorridorGraph(none,{},0).segments().empty());
}

static void round_world() {
    std::mt19937 rng(107);
    const auto grid=Lattice::globe(4);
    std::vector<TravelCell> cells(grid.size());
    std::vector<CellIndex> order;
    for (CellIndex i=0;i<cells.size();++i) {
        cells[i]={static_cast<std::uint32_t>(1+rng()%100),rng()%15==0};
        if (cells[i].terminal || rng()%5==0) order.push_back(i);
    }
    std::shuffle(order.begin(),order.end(),rng);
    AccessMap map(grid,cells);
    CorridorGraph graph(map,order);
    bool seam=false;
    for (std::size_t i=0;i<graph.segments().size();++i) {
        const auto segment=graph.segments()[i];
        const auto path=graph.trace(i);
        CHECK(path.front()==Waypoint{order[segment.from],0});
        CHECK(path.back()==Waypoint{order[segment.to],segment.cost});
        for (std::size_t k=1;k<path.size();++k) {
            auto a=path[k-1],b=path[k];
            auto n=grid.neighbors(a.cell);
            CHECK(std::count(n.begin(),n.end(),b.cell)==1);
            seam|=grid.cell(a.cell).face!=grid.cell(b.cell).face;
            auto w=(cells[a.cell].effort+cells[b.cell].effort+1u)/2;
            CHECK(a.cost+w==b.cost);
            auto t=(static_cast<double>(a.cost)+w*.5)/static_cast<double>(segment.cost);
            auto p=graph.position(i,t);
            CHECK(p.a==a.cell && p.b==b.cell && std::abs(p.fraction-.5)<1e-11);
        }
    }
    CHECK(seam);
}

static void catalog_test() {
    const auto grid=Lattice::rectangle(3,3);
    constexpr std::array<CellIndex,2> stops{3,5};
    auto graph=[&](CellIndex avoid) {
        std::vector<TravelCell> cells(9,{1});
        cells[3].terminal=cells[5].terminal=true;
        cells[4].effort=cells[avoid].effort=0;
        return std::make_shared<CorridorGraph>(AccessMap(grid,cells),stops);
    };
    auto a=graph(1),b=graph(7),c=graph(1);
    CorridorCatalog data({a,b,c});
    CHECK(data.layers()==3 && data.entries().size()==2 && data.storage_bytes()>0);
    CHECK(data.entries()[0].segment==data.entries()[1].segment);
    CHECK(!std::ranges::equal(data.trace(0),data.trace(1)));
    CHECK(data.ids(0)[0]==0 && data.ids(1)[0]==1 && data.ids(2)[0]==0);
    CHECK(data.entries()[0].layers==5 && data.entries()[1].layers==2);
    CHECK(!data.entries()[0].available(64));
    CHECK(data.position(0,.5).a!=data.position(1,.5).a);
    std::vector<CorridorCatalog::Layer> many(64,a);
    CorridorCatalog all(many);
    CHECK(all.entries().size()==1 && all.entries()[0].layers==UINT64_MAX);
    many.push_back(a);
    THROWS_AS(std::invalid_argument,CorridorCatalog(many));
    THROWS_AS(std::invalid_argument,CorridorCatalog({}));
    THROWS_AS(std::invalid_argument,CorridorCatalog({a,nullptr}));
    THROWS_AS(std::length_error,CorridorCatalog({a,b},1));
    THROWS_AS(std::out_of_range,data.trace(2));
    auto other=std::make_shared<CorridorGraph>(
        AccessMap(grid,std::vector<TravelCell>(9,{1})),std::array<CellIndex,1>{0});
    THROWS_AS(std::invalid_argument,CorridorCatalog({a,other}));
}
int main() {
    catalog_test();
    linear();
    round_world();
}
