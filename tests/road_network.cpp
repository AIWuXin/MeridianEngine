#include "check.hpp"
#include <meridian/road_network.hpp>
#include <algorithm>
#include <array>
#include <random>
#include <sstream>

namespace {
using namespace meridian;
using U=std::uint32_t;
std::string encode(const RoadNetwork& db) {
    std::ostringstream stream(std::ios::binary);
    ArchiveWriter writer(stream,{1,22,db.traffic().now()});
    U tag=2;
    db.write(writer,tag);
    writer.finish();
    return stream.str();
}
RoadNetwork decode(const std::string& bytes) {
    std::istringstream stream(bytes,std::ios::binary);
    ArchiveReader input(stream);
    U tag=2;
    auto copy=RoadNetwork::read(input,tag);
    input.finish();
    return copy;
}
void transitions() {
    const std::array<Road,4> links{{
        {10,{0,1,{2,1}}},{20,{1,2,{5,1}}},{30,{3,2,{2,1}}},{40,{4,5,{3,1}}}
    }};
    RoadNetwork city({0,1,1,2,3,3},links);
    CHECK(city.route(0,2).cost==7);
    for (TripId i=1;i<=4;++i) CHECK(city.submit({i,0,2}));
    for (TripId i=5;i<=9;++i) CHECK(city.submit({i,4,5}));
    CHECK(city.step().empty());
    CHECK(city.traffic().counts().queued==7 && city.traffic().counts().moving==2);
    const auto unrelated=*city.traffic().find(6);
    const auto before=encode(city);
    const RoadEdit close{0,RoadAction::passage,20,{1,2,{5,0}}};
    CHECK(city.preview(close)==RoadError::none && before==encode(city));
    CHECK(city.preview({0,RoadAction::add,10,{0,2,{}}})==RoadError::duplicate);
    CHECK(city.preview({0,RoadAction::passage,20,{0,2,{}}})==RoadError::invalid);
    CHECK(!city.apply({0,RoadAction::add,50,{0,2,{0,1}}}).accepted());
    CHECK(before==encode(city));
    const auto impact=city.apply(close);
    CHECK(impact.accepted() && impact.origins==2 && impact.partitions==2);
    CHECK(impact.replanned==3 && impact.invalidated_entries>=2 && impact.fallback==RoadFallback::none);
    CHECK(city.preview(close)==RoadError::stale && !city.route(0,2).reachable());
    CHECK(*city.traffic().find(6)==unrelated && city.traffic().find(1)->due==2);
    CHECK(city.submit({10,1,2}) && city.step().empty());
    CHECK(city.traffic().counts().blocked==4);
    auto resumed=decode(encode(city));
    CHECK(encode(city)==encode(resumed));
    auto add=resumed.apply({1,RoadAction::add,50,{0,3,{1,2}}});
    CHECK(add.accepted() && add.replanned==3 && add.fallback==RoadFallback::adjacency_rebuild);
    CHECK(resumed.route(0,2).cost==3 && resumed.traffic().find(10)->stage==Stage::blocked);
    std::vector<Admission> admitted;
    static_cast<void>(resumed.step(&admitted));
    CHECK(resumed.traffic().find(2)->stage==Stage::moving && resumed.traffic().find(2)->due==3);
    CHECK(resumed.key(resumed.traffic().find(2)->link)==50);
    CHECK(resumed.apply({2,RoadAction::remove,50}).accepted() && !resumed.find(50));
    CHECK(resumed.traffic().find(2)->due==3);
    CHECK(resumed.preview({3,RoadAction::add,50,{0,3,{1,1}}})==RoadError::duplicate);
    CHECK(resumed.preview({3,RoadAction::remove,50})==RoadError::missing);
    auto x=decode(encode(resumed));
    CHECK(x.revision()==3 && !x.find(50) && x.traffic().find(2)->due==3);
    CHECK(x.apply({3,RoadAction::passage,20,{1,2,{2,4}}}).accepted());
    CHECK(x.route(0,2).cost==4);
    bool delivered=false;
    for (int t=0;t<16;++t) for (auto arrival:x.step()) if (arrival.id==2) {
        CHECK(arrival.finish==5 && arrival.waited==2);
        delivered=true;
    }
    CHECK(delivered && !x.traffic().counts().total());
}
// The oracle discards all route caches and replans *all* idle trips at
// every edit, including trips in a completely unrelated component.
void replay() {
    std::mt19937 rng(946);
    std::vector<Road> config;
    std::vector<Link> links;
    for (U j=0;j<3;++j) for (U i=0;i<6;++i) {
        const U from=j*6+i,to=j*6+(i+1)%6;
        links.push_back({from,to,{2,1}});
        config.push_back({links.size(),links.back()});
    }
    std::vector<U> groups(18);
    for (U i=0;i<18;++i) groups[i]=i/3;
    RoadNetwork world(groups,config);
    Transit full(18,links);
    for (U t=0;t<150;++t) {
        const auto action=t%11?RoadAction::passage:RoadAction::add;
        const U i=rng()%12;
        Link edge=links[i];
        if (action==RoadAction::add) {
            edge.to=(edge.from+4)%12;
            edge.passage={1,2};
            links.push_back(edge);
        } else {
            edge.passage={1+static_cast<U>(rng()%5),static_cast<U>(rng()%4)};
            links[i]=edge;
        }
        const auto result=world.apply({t,action,action==RoadAction::add?links.size():i+1,edge});
        CHECK(result.accepted() && result.partitions<=4);
        Transit prepared(18,links);
        CHECK(full.exchange_network(prepared));
        for (U j=0;j<10;++j) {
            const U start=rng()%18;
            const Request input{t*10+j+1,start,(start/6)*6+(start+4)%6,~0u,j%2};
            CHECK(full.submit(input) && world.submit(input));
            CHECK(world.route(start,input.destination)==full.route(start,input.destination));
        }
        std::vector<Admission> a,b;
        const auto arrived=full.step(UINT32_MAX,&a);
        const auto actual=world.step(&b);
        CHECK(std::ranges::equal(actual,arrived) && a==b);
        CHECK(world.traffic().snapshot()==full.snapshot());
        if (t%29==0) world=decode(encode(world));
    }
}
}
int main() {
    transitions();
    replay();
}
