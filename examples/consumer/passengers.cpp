#include <meridian/range_transit.hpp>
#include <iostream>

// A manifest describes ten separate travelers. The third departure can
// carry an urgent late arrival first. Ticket 110 reserves two seats.
int main() {
    using namespace meridian;
    RangeTransit ferry(2,{{0,1,{3,4}}});
    ferry.set_timetable({{{0,5,{0}}}});
    if (!ferry.submit({100,0,1,1,5},10)) return 1;
    if (!ferry.step().empty() || ferry.counts().moving!=4 || ferry.queue_size(0)!=6) return 2;
    const auto rank=ferry.queue_position(109);
    if (!rank || rank->ahead!=5 || rank->entry!=10) return 3;
    if (!ferry.skip_to(3)) return 4;
    auto first=ferry.step();
    if (first.size()!=1 || first.front()!=ArrivalRun{{100,0,3,0,1},4}) return 5;

    // Restore at a logical boundary. No id is generated or lost.
    RangeTransit next(1,{});
    if (!next.restore(ferry.snapshot()) || !next.skip_to(5)) return 6;
    if (!next.step().empty() || next.queue_size(0)!=2) return 7;
    if (!next.submit({110,0,1,1,0,2})) return 8;
    if (!next.step().empty() || next.queue_load(0)!=4) return 9;
    const auto last=next.queue_position(109);
    if (!last || last->ahead!=2 || last->units_ahead!=3 || last->entry!=10) return 10;
    if (!next.skip_to(8) || next.step().size()!=1 || !next.skip_to(10)) return 11;
    if (!next.step().empty() || !next.skip_to(13)) return 12;
    auto wave=next.step();
    if (wave.size()!=2 || wave[0]!=ArrivalRun{{108,0,13,10,1},2} ||
        wave[1]!=ArrivalRun{{110,6,13,4,1},1} || next.counts().total()) return 13;
    std::cout<<"passengers=11 seats=12 last_arrival=13\n";
}
