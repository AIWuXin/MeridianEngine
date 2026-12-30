#include "check.hpp"
#include <meridian/route_chains.hpp>
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <random>

using namespace meridian;
using U32=std::uint32_t;
using Links=std::vector<Link>;
namespace {
void basic() {
    // Two exits from node 0 tie on total path cost. The first original
    // edge wins, independently of the internal node addresses.
    Links links{
        {0,3,{4,3,3,1}},{0,2,{1,3,3,1}},{2,1,{6,3,3,1}},
        {1,2,{3,2}},{3,4,{2,3,3,1}},{4,1,{1,3,3}},{2,0,{3,2}}};
    RouteChains g(8,links,std::array<NodeId,3>{1,0,6});
    CHECK(g.nodes()==3 && g.compact(6)==2 && g.compact(7)==no_node);
    CHECK(g.compact(4)==no_node && g.links().size()==3 && g.storage_bytes()>0);
    CHECK(g.links()[0]==Link{0,1,{7,3,3,2}});
    CHECK(g.links()[1]==Link{0,1,{7,3,3,2}});
    CHECK(g.links()[2]==Link{1,0,{6,2}});
    CHECK(g.trace(0).size()==3 && g.trace(0)[1]==ChainStep{4,3,4,4,6});
    CHECK(g.chain_of(4)==0 && g.chain_of(2)==1 && g.chain_of(3)==2);
    CHECK(g.position(0,0).fraction==0 && g.position(0,7).fraction==1);
    CHECK(g.position(0,4).link==4 && g.position(0,4).fraction==0);
    CHECK(g.position(0,5.5).fraction==.75 && g.position(0,6).link==5);
    THROWS_AS(std::invalid_argument,g.position(0,7.01));
    THROWS_AS(std::invalid_argument,g.position(0,-1));
    THROWS_AS(std::invalid_argument,g.position(1,std::numeric_limits<double>::quiet_NaN()));
    THROWS_AS(std::out_of_range,g.trace(3));
    THROWS_AS(std::out_of_range,g.compact(8));
    THROWS_AS(std::out_of_range,g.chain_of(7));
    Routes search(g.nodes(),Links(g.links().begin(),g.links().end()));
    CHECK(search.next(0,1,3,3)==Hop{0,9});
    CHECK(!search.next(1,0,3,3).reachable());
    CHECK(search.next(1,0)==Hop{2,6});
    CHECK(RouteChains(3,{}).nodes()==0);
    THROWS_AS(std::invalid_argument,RouteChains(0,{}));
    THROWS_AS(std::invalid_argument,RouteChains(8,links,{},0));
    THROWS_AS(std::invalid_argument,RouteChains(8,links,{},6));
    THROWS_AS(std::out_of_range,RouteChains(8,links,std::array<NodeId,1>{8}));
    THROWS_AS(std::out_of_range,RouteChains(4,links));
    THROWS_AS(std::invalid_argument,RouteChains(3,Links{{0,1,{0}}}));
    THROWS_AS(std::invalid_argument,RouteChains(3,Links{{0,1,{1,4,4,UINT32_MAX}}}));
    RouteChains huge(3,Links{{0,1,{UINT32_MAX-5,1,1,5}},{1,2,{1,1,1}}});
    CHECK(huge.nodes()==3 && huge.links().size()==2);
}

void verify(NodeId n,const Links& edges,const std::vector<NodeId>& stops,U32 cap) {
    RouteChains g(n,edges,stops,cap);
    for (auto x:stops) CHECK(g.compact(x)!=no_node);
    auto points=g.original_nodes();
    CHECK(std::is_sorted(points.begin(),points.end()));
    for (NodeId i=0;i<points.size();++i) CHECK(g.compact(points[i])==i);
    std::vector<bool> found(edges.size());
    LinkId previous=0;
    for (LinkId i=0;i<g.links().size();++i) {
        const auto path=g.trace(i);
        const auto& e=g.links()[i];
        CHECK(!path.empty() && (!i || previous<path.front().link));
        previous=path.front().link;
        auto u=points[e.from];
        U32 ticks=0,cost=0;
        for (auto& s:path) {
            CHECK(!found[s.link] && g.chain_of(s.link)==i);
            found[s.link]=true;
            const auto& f=edges[s.link];
            CHECK(s.from==u && s.from==f.from && s.to==f.to);
            CHECK(e.passage.capacity==f.passage.capacity && e.passage.access==f.passage.access);
            CHECK(s.begin==ticks && g.position(i,ticks).link==s.link);
            ticks+=f.passage.ticks;
            cost+=f.passage.ticks+f.passage.penalty;
            CHECK(s.end==ticks);
            u=s.to;
        }
        CHECK(ticks==e.passage.ticks && cost==ticks+e.passage.penalty && cost<=cap);
        CHECK(u==points[e.to]);
    }
    CHECK(std::all_of(found.begin(),found.end(),[](bool flag){return flag;}));
    if (!g.nodes()) return;
    Routes full(n,edges),small(g.nodes(),Links(g.links().begin(),g.links().end()));
    for (RouteProfile p:std::array<RouteProfile,4>{{{1,1},{2,2},{3,1},{UINT32_MAX,3}}})
        for (auto to:points) for (auto from:points) {
            auto a=full.next(from,to,p.access,p.units);
            auto b=small.next(g.compact(from),g.compact(to),p.access,p.units);
            CHECK(a.cost==b.cost);
            CHECK(a.via==(b.via==no_link?no_link:g.trace(b.via).front().link));
        }
}
void shapes() {
    Links ring;
    for (NodeId u=10;u>0;--u) ring.push_back({u-1,u%10,{2,3,1}});
    auto cycle=RouteChains(10,ring);
    CHECK(cycle.nodes()==1 && cycle.compact(0)==0 && cycle.trace(0).size()==10);
    for (U32 i=0;i<10;++i) ring.push_back({ring[i].to,ring[i].from,{7,2,3,1}});
    verify(10,ring,{},UINT32_MAX);
    CHECK(RouteChains(10,ring).links().size()==2);
    for (U32 cap:{8,14,19,40}) verify(10,ring,{},cap);
    ring.push_back({1,2,{}});
    ring.push_back({3,3,{}});
    verify(10,ring,{5,5,6},18);
    RouteChains locks(4,Links{{0,1,{1,2,1}},{1,2,{1,2,2}},{2,3,{1,4,2}}});
    CHECK(locks.nodes()==4);
    // Extreme run length must not consume stack proportional to the graph.
    Links line(100'000);
    for (NodeId u=0;u<line.size();++u) line[u]={u,u+1,{1}};
    RouteChains long_run(100'001,line);
    CHECK(long_run.nodes()==2 && long_run.position(0,98'001.5).from==98'001);
    std::mt19937 gen(64101);
    auto any=[&](U32 range){return static_cast<U32>(gen()%range);};
    for (int trial=0;trial<180;++trial) {
        const auto n=3+any(27);
        Links edges;
        std::vector<NodeId> pins;
        for (NodeId i=0;i<n;++i) {
            auto j=(i+1)%n;
            if (any(16)) edges.push_back({i,j,{1+any(7),2,3,any(3)}});
            if (any(4)) edges.push_back({j,i,{1+any(5),3,2,any(3)}});
            if (!any(8)) pins.push_back(i);
            if (!any(8)) edges.push_back({i,any(n),{1+any(3),any(4),any(4)}});
        }
        std::shuffle(edges.begin(),edges.end(),gen);
        verify(n,edges,pins,10+any(45));
    }
}
void simulated() {
    // Independent queues in both directions, plus a merge at 4.
    Links raw;
    for (NodeId i=0;i<9;++i) {
        raw.push_back({i,i+1,{1+i%3,3}});
        raw.push_back({i+1,i,{2,4}});
    }
    raw.push_back({10,4,{1,2}});
    RouteChains g(11,raw);
    Transit a(11,raw),b(g.nodes(),Links(g.links().begin(),g.links().end()));
    U32 done=0;
    for (U32 t=0;t<500;++t) {
        if (t<40) for (U32 j=0;j<10;++j) {
            const U32 from=j%3==0?10u:j%3==1?0u:9u,to=from==9?0u:9u;
            Request r{10*t+j,from,to,1,j%2,1+(j%2)};
            CHECK(a.submit(r));
            r.origin=g.compact(from);
            r.destination=g.compact(to);
            CHECK(b.submit(r));
        }
        auto old=a.step(),now=b.step();
        CHECK(old.size()==now.size());
        for (U32 i=0;i<old.size();++i) {
            CHECK(old[i].finish==now[i].finish && old[i].id==now[i].id);
            CHECK(old[i].waited==now[i].waited && old[i].hops>=now[i].hops);
            ++done;
        }
    }
    CHECK(done==400);
}
} // namespace
int main() {
    basic();
    shapes();
    simulated();
}
