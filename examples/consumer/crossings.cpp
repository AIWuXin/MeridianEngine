#include <meridian/executor.hpp>
#include <meridian/range_transit.hpp>
#include <array>
#include <iostream>

int main() {
    using namespace meridian;
    // Two towns, a junction and an island. The two parallel crossings
    // have independent limits. The fast one has one seat per step.
    RangeTransit net(7,{{0,1,{1,4}},{2,3,{1,4}},{1,4,{1,4}},{3,4,{1,4}},
                        {4,5,{2,1}},{4,5,{4,2}},{5,6,{1,4}}});
    Executor pool(2);
    const std::array sizes{2u,2u,1u,2u};
    const std::array profiles{RouteProfile{}};
    if (!net.prepare_regions(sizes,profiles,{1},&pool)) return 1;
    if (net.route(0,6)!=Hop{0,5} || net.route(2,6)!=Hop{1,5}) return 2;
    if (!net.submit({100,0,6,UINT32_MAX,4},2) || !net.submit({102,2,6})) return 3;
    for (unsigned t=0;t<3;++t) if (!net.step().empty()) return 4;
    auto rank=net.queue_position(101);
    if (net.queue_size(4)!=2 || !rank || rank->ahead!=1 || rank->entry!=4) return 5;

    // Ticket 102 has entered. Closing the link cannot revoke its exit.
    // Tickets 100 and 101 take the detour and retain one step of waiting.
    net.change(4,{2,0});
    if (net.route(4,6)!=Hop{5,5}) return 6;
    if (!net.step().empty() || !net.step().empty()) return 7;
    auto first=net.step();
    if (first.size()!=1 || first[0]!=ArrivalRun{{102,0,5,0,4},1}) return 8;
    if (!net.skip_to(7) || !net.step().empty()) return 9;
    auto last=net.step();
    if (last.size()!=1 || last[0]!=ArrivalRun{{100,0,8,1,4},2}) return 10;
    const auto stats=net.network().region_stats();
    if (stats.gates!=4 || stats.gate_searches!=2 || stats.region_rebuilds) return 11;
    std::cout<<"served=3 first=5 last=8 gates="<<stats.gates<<'\n';
}
