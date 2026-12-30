#include <meridian/calendar.hpp>
#include <meridian/transit.hpp>
#include <algorithm>
#include <iostream>

// Two passengers, one seat per departure, and a long interruption.
// Both the host and the transport system can wake the simulation.
int main() {
    using namespace meridian;
    Transit line(3,{{0,1,{4,1}},{1,2,{6,1}}});
    line.set_timetable({{{0,1000,{100}}}});
    Calendar commands;
    enum : unsigned { board,close_route,reopen };
    if (!commands.push({0,0,0,0,board}) ||
        !commands.push({120,0,0,0,close_route}) ||
        !commands.push({2'000'000,0,0,0,reopen})) return 1;
    std::vector<Event> todo;
    unsigned ticks=0,done=0;
    for (;;) {
        const Tick at=std::min(commands.next_deadline(),line.next_action());
        if (at==UINT64_MAX) break;
        if (!commands.skip_to(at) || !line.skip_to(at) || !commands.pop(todo)) return 2;
        for (auto event:todo) {
            if (event.payload==board) {
                if (!line.submit({1,0,2}) || !line.submit({2,0,2})) return 3;
            } else line.change(0,{4,event.payload==reopen?1u:0u});
        }
        for (auto a:line.step()) {
            const Tick expected=a.id==1?110:2'000'110;
            if (a.id!=++done || a.finish!=expected || a.waited!=expected-10) return 4;
            std::cout<<a.id<<" arrived "<<a.finish<<" waited "<<a.waited<<'\n';
        }
        ++ticks;
    }
    std::cout<<ticks<<" active ticks out of "<<line.now()<<'\n';
    return ticks==9 && done==2 && !line.counts().total()?0:5;
}
