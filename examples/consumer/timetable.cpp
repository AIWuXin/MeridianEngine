#include <meridian/transit.hpp>
#include <iostream>
int main() {
    using namespace meridian;
    Transit t(3, {{0,1,{2,2}}, {1,2,{1,2}}, {0,2,{6,1}}});
    t.set_timetable({{{0,10,{1,6}}},ServiceRouting::earliest});
    const auto morning=t.plan(0,2,1);
    const auto later=t.plan(0,2,2);
    if (morning!=Hop{0,3} || later!=Hop{2,6}) return 1;
    for (unsigned id=1;id<=3;++id)
        if (!t.submit({id,0,2})) return 2;
    if (!t.step().empty()) return 3;
    auto waiting=t.queue_position(3);
    if (!waiting || waiting->ahead!=2 || waiting->entry!=6) return 4;
    unsigned completed=0;
    while (t.counts().total() && t.now()<20) {
        for (auto a:t.step()) {
            if (a.id!=++completed || a.finish!=(a.id==3?9u:4u)) return 5;
            std::cout<<a.id<<" arrived "<<a.finish<<" waited "<<a.waited<<'\n';
        }
    }
    return completed==3 ? 0 : 6;
}
