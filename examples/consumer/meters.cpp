#include <meridian/meters.hpp>
#include <array>
#include <iostream>

int main() {
    using namespace meridian;
    // Progress climbs toward 25. Resetting a completed meter is an explicit
    // application decision. No worker or recipe is built into the library.
    std::array rows{Meter{0,25,2}};
    Meters work(rows);
    if (work.next()!=13 || !work.advance(3).empty()) return 1;
    std::array changes{MeterEdit{0,{6,25,2},{6,25,4}}};
    if (!work.apply(changes) || work.next()!=8) return 2;

    auto forecast=work.freeze().branch();
    auto hits=forecast.advance(8);
    if (hits.size()!=1 || hits.front()!=MeterHit{0,4,25,1}) return 3;
    // A live interruption changes the rate after the prediction.
    if (!work.advance(5).empty()) return 4;
    std::array slowdown{MeterEdit{0,{14,25,4},{14,25,3}}};
    if (!work.apply(slowdown) || work.commit(forecast,8)) return 5;
    if (work.next()!=9) return 6;
    auto actual=work.advance(9);
    if (actual.size()!=1 || actual.front()!=MeterHit{0,3,25,1}) return 7;
    std::cout<<"finished at "<<work.now()<<" with "<<actual.front().unused
             <<" unit of last-tick capacity left\n";
    return work.at(0)==Meter{25,25,0} && !work.next() ? 0 : 8;
}
