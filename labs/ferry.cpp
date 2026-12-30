#include "shipments.hpp"
#include <iomanip>
#include <string>

namespace {
using namespace lab;
using U32=std::uint32_t;
using U64=std::uint64_t;
struct FerryResult {
    U64 wait{},late{},passengers{},sailings{},changed{},digest{},arrived{};
    bool operator==(const FerryResult&) const = default;
};

FerryResult run(U32 mode,bool closed,bool restore,const std::vector<Tick>* baseline,
           std::vector<Tick>* finished) {
    Crossing city(42);
    Shipments book;
    auto& t=city.transport;
    if (mode==3) {
        // Independently run the full phase expansion on the same traffic.
        // Disconnected zero-capacity loops force the dense solver without
        // changing any usable edge or its id.
        auto graph=Crossing::layout();
        const auto old=static_cast<LinkId>(graph.size());
        for (U32 i=0;i<7;++i) graph.push_back({0,0,{1,0}});
        t=Transit(Crossing::nodes,std::move(graph),12);
        city.ferry(2);
        auto table=t.timetable();
        for (U32 i=0;i<7;++i) table.lines.push_back({old+i,1,{0}});
        t.set_timetable(std::move(table));
        require(t.service_stats().phases && !t.service_stats().stops,"dense expansion unavailable");
    } else city.ferry(mode);
    std::cout<<"mode="<<mode<<" closed="<<closed<<" restore="<<restore;
    FerryResult result;
    Samples ticks;
    Tick peak=0;
    double cold=0,close=0;
    U32 observed=UINT32_MAX;
    std::optional<Tick> predicted;
    Tick entered=0,queued=0;
    std::size_t ahead=0;
    for (U32 tick=0;tick<1000 && city.delivered<Crossing::requests;++tick) {
        const auto from=city.sent;
        Stopwatch elapsed;
        const auto arrived=city.step(closed);
        book.step(city,from,arrived);
        const auto ms=elapsed.ms();
        ticks.add(ms);
        if (!tick) cold=ms;
        if (tick==Crossing::close_at) close=ms;
        const auto n=t.queue_size(4);
        peak=std::max(peak,static_cast<Tick>(n));
        // Count only observed eastbound entries on the service.
        // Check every actual ferry entry and its batch size without enabling
        // an admission log for all the ordinary streets in the timed run.
        if (restore) {
            if (tick==110) require(t.restore(t.snapshot()),"timetable resume failed");
            U32 on=0;
            for (U32 id=0;id<city.sent;++id) {
                const auto* j=t.find(id);
                if (!j || j->link!=4) continue;
                if (j->stage==Stage::moving && j->entered==tick) {
                    ++on;
                    if (id==observed) entered=tick;
                }
                if (mode && observed==UINT32_MAX && j->stage==Stage::queued && n>=100 &&
                    (!closed || (tick>=210 && id>=35'000))) {
                    auto info=t.queue_position(id);
                    require(info && info->entry && info->next,"missing queue prediction");
                    observed=id;
                    predicted=info->entry;
                    queued=tick;
                    ahead=info->ahead;
                }
            }
            require(!mode || !on || tick%20==0 || tick%20==8,"off-schedule ferry");
            require(on<=(mode?300u:30u),"overloaded ferry");
            if (on) ++result.sailings;
            result.passengers+=on;
        }
    }
    require(city.delivered==Crossing::requests && book.delivered==city.delivered &&
            book.received==100'000 && !t.counts().total(),"lost a commuter or a shipment");
    if (predicted) require(*predicted==entered,"unchanged ferry queue forecast diverged");
    for (U32 id=0;id<Crossing::requests;++id) {
        const auto finish=city.local[id].finish;
        if (finished) finished->push_back(finish);
        if (baseline && baseline->at(id)!=finish) ++result.changed;
    }
    result.wait=city.wait_total;
    result.late=book.late_count;
    result.digest=city.digest^book.audit();
    result.arrived=book.received;
    auto stats=t.service_stats();
    std::cout<<" last_tick="<<city.last_tick<<" changed_vs_continuous="<<result.changed
             <<" wait="<<result.wait<<" late="<<result.late<<" peak_ferry_queue="<<peak
             <<" received="<<book.received<<" digest="<<result.digest
             <<" phases="<<stats.phases<<" stops="<<stats.stops<<" trees="<<stats.builds<<" labels="<<stats.label_bytes
             <<" hits="<<stats.hits<<" cold_ms="<<cold<<" close_ms="<<close;
    if (restore) std::cout<<" boarded="<<result.passengers<<" sailings="<<result.sailings;
    if (predicted) std::cout<<" id="<<observed<<" at="<<queued<<" ahead="<<ahead
                            <<" predicted="<<*predicted<<" entered="<<entered;
    std::cout<<'\n';
    ticks.print("travel_and_transfer");
    return result;
}
}
int main() try {
    std::cout<<"commuters=40000 stations=8 average_ferry_slots=30 period=20 offsets=0,8 "
                "mode_0=continuous mode_1=timetable mode_2=earliest mode_3=expanded_reference\n";
    for (bool closed:{false,true}) {
        std::vector<Tick> base;
        FerryResult condensed;
        for (U32 m=0;m<=3;++m) {
            auto warm=run(m,closed,false,m?&base:nullptr,m?nullptr:&base);
            auto audit=run(m,closed,true,&base,nullptr);
            require(audit.sailings && audit.passengers,"unused ferry");
            if (m==2) condensed=audit;
            if (m==3) require(condensed==audit,"condensed and full phase labels disagree");
            audit.sailings=audit.passengers=0;
            require(warm==audit,"replay diverged");
        }
    }
    memory();
    std::cout<<"result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
