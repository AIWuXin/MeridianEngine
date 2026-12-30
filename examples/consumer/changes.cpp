#include <meridian/calendar.hpp>
#include <meridian/corridor_graph.hpp>
#include <meridian/executor.hpp>
#include <meridian/mip_atlas.hpp>
#include <meridian/transit.hpp>

#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <utility>
#include <vector>

// A six-cell world. The first load fits on the original road. A rising
// water level at tick 1 forces the second load to use a longer detour.
//
//       0 -- 1 -- 2       0  ##  2
//       |    |    |  ->   |      |
//       3 -- 4 -- 5       3 -- 4--5
int main() {
    using namespace meridian;
    using namespace meridian::planet;
    using namespace meridian::pixels;
    const auto grid=Lattice::rectangle(3,2);
    const std::array<CellIndex,2> stops{0,2};
    std::vector<TravelCell> cells(6);
    cells[0].terminal=cells[2].terminal=true;
    AccessMap access(grid,std::move(cells));
    auto low=std::make_shared<CorridorGraph>(access,stops);
    if (!access.apply(std::array{TravelEdit{1,{1,false},{0,false}}})) return 1;
    auto high=std::make_shared<CorridorGraph>(access,stops);
    CorridorCatalog geometry({low,high});
    if (geometry.entries().size()!=2 || geometry.trace(0).size()!=3 ||
        geometry.trace(1).size()!=5) return 2;

    // Stable link ids in both versions. An inactive edge admits zero
    // people. It still carries traffic admitted before the exchange.
    const auto build=[&](std::uint32_t layer) {
        std::vector<Link> roads;
        for (const auto& row:geometry.entries()) {
            const auto& s=row.segment;
            const auto duration=static_cast<std::uint32_t>(s.cost);
            roads.push_back({s.from,s.to,{duration,row.available(layer)?2u:0u}});
        }
        return Transit(2,std::move(roads));
    };
    auto live=build(0);
    auto replacement=build(1);
    const std::array<RouteProfile,2> profiles{{{1,2},{2,1}}};
    if (!live.prepare_profiles(profiles) || !replacement.prepare_profiles(profiles)) return 3;
    if (live.route(0,1,profiles[0]).cost!=2 || replacement.route(0,1,profiles[1]).cost!=4) return 4;

    // The single writer moves a whole deadline into the calendar.
    Executor workers(2);
    Calendar clock;
    std::vector<Event> commands{{0,0,0,1,12},{0,0,0,0,11}};
    if (!clock.push_owned(commands) || !commands.empty() || !clock.push({1,1,0,0,0})) return 5;
    std::vector<Admission> entries;
    std::uint32_t delivered=0;
    for (Tick tick=0;tick<6;++tick) {
        if (!clock.pop(commands,&workers)) return 6;
        for (const auto& cmd:commands) {
            if (cmd.phase==0) {
                const auto p=profiles[cmd.sequence];
                if (!live.submit({cmd.payload,0,1,p.access,0,p.units})) return 7;
            } else if (!live.exchange_network(replacement)) return 8;
        }
        auto done=live.step(UINT32_MAX,&entries);
        if (tick<2 && (entries.size()!=1 || entries.front().link!=tick)) return 9;
        for (const auto& arrival:done) {
            if (arrival.id!=11+delivered || arrival.finish!=(delivered?5u:2u) ||
                arrival.waited!=delivered) return 10;
            ++delivered;
        }
    }
    if (delivered!=2 || live.counts().total()) return 11;

    // A miniaturized sprite keeps its anchor and remains selectable.
    std::array<Palette,1> colors{};
    colors[0][0]=rgba(0xe3ad44);
    std::array<std::uint8_t,8*8> ink{};
    const Rect region{0,0,8,8};
    MipAtlas atlas({8,8,ink,colors},std::array{region});
    Batch frame;
    frame.begin(64,64);
    const Sprite icon{{region,4,4},{0,0,12},32,32,.25f,.25f,0,1,true,12};
    if (!frame.add(icon,atlas)) return 12;
    const auto list=frame.finish();
    if (list.size()!=1 || list[0].width!=2 || list[0].texels.width>=8) return 13;
    const auto hit=frame.pick(32,32,atlas.view(colors));
    if (!hit || hit->token!=12) return 14;

    std::cout<<"Arrivals at ticks 2 and 5. The detour kept a one-tick wait. Icon 12 picked.\n";
}
