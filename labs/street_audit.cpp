#include "street_frame.hpp"
#include <iomanip>

namespace {
using namespace lab;
using namespace lab::city;

// A slower oracle. Scan ids without the page iterator. Walk original
// successive grid edges, not the presentation lookup table.
void reference(const StreetDay& day,std::vector<Stride>& out) {
    const auto tick=day.now()-1;
    const auto& net=day.roads.graph();
    out.clear();
    for (U32 id=0;id<day.residents;++id) {
        const auto* j=day.transit.find(id);
        if (!j) continue;
        U64 waited=j->waited;
        Point p,delta{};
        if (j->stage==Stage::queued) {
            waited+=day.now()-j->ready;
            p=location(net.original_nodes()[j->node]);
        } else {
            require(j->stage==Stage::moving && j->entered<=tick && tick<j->due,"bad commitment");
            auto t=tick-j->entered;
            const auto path=net.trace(j->link);
            auto edge=std::find_if(path.begin(),path.end(),[&](const ChainStep& s){return t<s.end;});
            require(edge!=path.end() && t>=edge->begin,"missing segment");
            const auto a=location(edge->from),b=location(edge->to);
            delta=(b-a)*(1./(edge->end-edge->begin));
            p=a+delta*double(t-edge->begin);
        }
        out.push_back({id,static_cast<U32>(waited),static_cast<float>(p.x),
            static_cast<float>(p.y),static_cast<float>(delta.x),static_cast<float>(delta.y)});
    }
}

struct Track {
    Point point{};
    U32 until{},wait{};
};
bool same(Point a,Point b) noexcept {return a.x==b.x && a.y==b.y;}
void run(U32 people) {
    District town;
    Streets map(town.view,Streets::Width::narrow);
    StreetDay day(map,people);
    Stopwatch timer;
    StreetCapture capture(day);
    StreetFrame frame;
    capture.copy(day,frame);
    const auto setup=timer.ms();
    std::vector<Stride> raw;
    raw.reserve(people);
    std::vector<Track> tracks(people);
    for (U32 i=0;i<people;++i) {
        auto& a=frame.addresses->at(i);
        require(a.house==day.door(i,false).plot && a.work==day.door(i,true).plot &&
            a.home==day.door(i,false).cell && a.job==day.door(i,true).cell,"different door");
        tracks[i].point=location(a.home);
    }
    Samples scan,lookup;
    U64 active=0,moving=0,queued=0,departures=0,arrivals=0,shared=0;
    U32 peak=0;
    for (U32 t=0;t<StreetDay::duration;++t) {
        day.step();
        auto direct=[&] {
            Stopwatch cost;
            reference(day,raw);
            if (!raw.empty()) scan.add(cost.ms());
        };
        auto fast=[&] {
            Stopwatch cost;
            capture.copy(day,frame);
            if (!frame.active.empty()) lookup.add(cost.ms());
        };
        // ABBA reorders the two observations, never the authoritative tick.
        if (t%4==0 || t%4==3) {direct();fast();}
        else {fast();direct();}
        require(frame.active.size()==raw.size() && frame.sent==frame.arrived+raw.size() &&
            frame.tick==t+1 && frame.leg==t/StreetDay::return_at,"street totals disagree");
        active+=raw.size();
        U32 row_queue=0;
        for (U32 k=0;k<raw.size();++k) {
            const auto& m=frame.active[k];
            const auto& check=raw[k];
            require(m.id==check.id && m.waited==check.waited && same(m.at(0),check.at(0)) &&
                same(m.at(1),check.at(1)),"different stride");
            const auto id=m.id;
            const auto& address=frame.addresses->at(id);
            auto& point=tracks[id];
            if (t==day.start(id,frame.leg)) {
                require(same(point.point,location(frame.leg?address.job:address.home)),"start missed door");
                point.wait=0;
                ++departures;
            } else require(point.until==t,"gap in route");
            require(same(point.point,m.at(0)),"route discontinuity");
            point.wait+=m.queued();
            require(m.waited==point.wait,"personal wait mismatch");
            point.until=t+1;
            point.point=m.at(1);
            row_queue+=m.queued();
        }
        require(row_queue==frame.count.queued && raw.size()-row_queue==frame.count.moving,
            "queue total mismatch");
        queued+=row_queue;
        moving+=raw.size()-row_queue;
        peak=std::max(peak,static_cast<U32>(raw.size()));
        if (t+1==(frame.leg+1)*StreetDay::return_at) {
            for (U32 id=0;id<people;++id) {
                auto& status=tracks[id];
                const auto& finish=day.outcome(id,frame.leg);
                auto at=frame.where(id,.5);
                // Two distinct plots can have the very same entrance.
                // Such trips complete on submission without a moving frame.
                if (finish.finish==day.start(id,frame.leg)) {
                    const auto& address=frame.addresses->at(id);
                    require(!finish.wait && !finish.hops && !finish.crossings &&
                        address.home==address.job && same(status.point,at),"invalid zero-hop trip");
                    ++departures;
                    ++shared;
                    status.until=finish.finish;
                    status.wait=0;
                }
                if (status.until!=finish.finish || status.wait!=finish.wait ||
                    !same(status.point,at) || !same(at,location(day.door(id,!frame.leg).cell)))
                    std::cerr<<"resident="<<id<<" leg="<<frame.leg<<" tick="<<status.until
                        <<" finish="<<finish.finish<<" wait="<<status.wait<<"/"<<finish.wait
                        <<" x="<<status.point.x<<"/"<<at.x<<" y="<<status.point.y<<"/"<<at.y<<'\n';
                require(status.until==finish.finish && status.wait==finish.wait &&
                    same(status.point,at) && same(at,location(day.door(id,!frame.leg).cell)),
                    "arrival missed door");
                ++arrivals;
            }
        }
    }
    const auto integral=day.stats[0].elapsed+day.stats[1].elapsed;
    const auto line=day.stats[0].waits+day.stats[1].waits;
    require(day.complete() && active==integral && active==moving+queued && queued==line &&
        arrivals==departures && departures==2ull*people,"incomplete presentation audit");
    std::cout<<"street_audit riders="<<people<<" ticks="<<day.now()<<" order=ABBA setup_ms="<<setup
        <<" layout="<<town.places.digest<<" streets_digest="<<map.digest<<" graph_bytes="<<map.graph().storage_bytes()
        <<" pose_bytes="<<capture.pose_bytes()<<" roster="<<day.roster<<'\n';
    scan.print("reference_active");
    lookup.print("lookup_active");
    std::cout<<"departures="<<departures<<" arrivals="<<arrivals<<" strides="<<active<<" peak="<<peak
        <<" shared_door_trips="<<shared
        <<" queued="<<queued<<" moving="<<moving<<" elapsed="<<integral<<" waited="<<line
        <<" digest="<<day.digest()<<" gap_free=1 same_positions=1 same_waits=1\n";
    memory();
    std::cout<<"result=PASS\n";
}
} // namespace
int main(int argc,char** argv) try {
    run(argc>1?number(argv[1],1,100'000):100'000u);
} catch (const std::exception& e) {
    std::cerr<<"street_audit: "<<e.what()<<'\n';
    return 1;
}
