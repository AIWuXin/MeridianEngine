#include "shipments.hpp"
#include <iomanip>
#include <iostream>
namespace {
using namespace lab;
struct Observation {
    std::uint64_t id{},ticket{},start{},finish{},wait{},on_time{},received{},late_count{};
    LinkId edge=no_link;
};
Observation run(bool closed) {
    Crossing c(42);
    Shipments f;
    Samples times;
    Observation result;
    for (unsigned tick=0;tick<1000 && c.delivered<Crossing::requests;++tick) {
        const auto from=c.sent;
        Stopwatch elapsed;
        const auto arrived=c.step(closed);
        f.step(c,from,arrived);
        times.add(elapsed.ms());
        if (tick==99) {
            for (unsigned id=0;id<c.sent;++id) {
                auto j=c.transport.find(id);
                if (j && j->stage==Stage::queued && j->link==0) {
                    result.id=id; result.ticket=f.ticket(id); result.start=j->start;
                    const auto* booking=f.lookup(result.ticket);
                    require(booking && booking->sent && booking->sent->tick==j->start,"missing order");
                    break;
                }
            }
            require(result.ticket!=0,"no queued shipment");
        }
        if (result.ticket) {
            auto j=c.transport.find(result.id);
            if (j && j->stage==Stage::moving && j->link<6) result.edge=j->link;
        }
    }
    const auto& row=c.local.at(static_cast<std::size_t>(result.id));
    result.finish=row.finish;
    result.wait=row.wait;
    result.received=f.received;
    result.on_time=f.on_time;
    result.late_count=f.late_count;
    require(c.delivered==Crossing::requests && f.delivered==c.delivered &&
        f.sent==100'000 && !f.lookup(result.ticket) && result.edge!=no_link,"failed delivery");
    std::cout<<"closed="<<closed<<" orders="<<f.delivered<<" received="<<f.received
             <<" transferred="<<f.received*3<<" within_"<<Shipments::allowance<<"_ticks="<<f.on_time
             <<" late_orders="<<f.late_count<<" peak_open="<<f.peak_open
             <<" shipment_digest="<<f.audit()<<" trip_digest="<<c.digest<<'\n';
    std::cout<<"sample id="<<result.id<<" ticket="<<result.ticket<<" dispatch="<<result.start
             <<" queued_on=0 at=99 crossed_on="<<result.edge<<" arrival="<<result.finish
             <<" wait="<<result.wait<<" deadline="<<result.start+Shipments::allowance<<'\n';
    times.print("travel_and_exchange");
    return result;
}
}
int main() try {
    std::cout<<"supply seed=42 warmup=0\n";
    auto open=run(false);
    auto shut=run(true);
    require(open.received==shut.received && open.id==shut.id && open.ticket==shut.ticket &&
        open.edge==0 && shut.edge!=0 && open.on_time>shut.on_time &&
        open.finish<shut.finish,"expected a visible detour");
    std::cout<<"lost_timely_units="<<open.on_time-shut.on_time<<" added_late_orders="
             <<shut.late_count-open.late_count<<" sample_delay="<<shut.finish-open.finish
             <<" result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
