#include "check.hpp"
#include "../labs/traffic_frame.hpp"
#include <sstream>
#include <numeric>

namespace {
using namespace lab;
constexpr U32 population=600'000;
std::string encode(const Scenario::Frozen& f) {
    std::ostringstream bytes(std::ios::binary);
    ArchiveWriter out(bytes,f.header,ArchivePacking::compact);
    f.save(out);
    out.finish();
    return bytes.str();
}
std::unique_ptr<Scenario> restore(const std::string& bytes) {
    std::istringstream data(bytes,std::ios::binary);
    ArchiveReader in(data,{256ull<<20,256});
    return Scenario::load(in);
}
void verify(const Scenario& w,city::StreetCapture& poses,TrafficFrame& out,U32 id) {
    const auto now=w.calendar.now();
    const auto today=now?(now-1)/Crossing::cycle*Crossing::cycle:0;
    const auto phase=now-today;
    auto& c=w.cities.front();
    auto& b=*c.back;
    CHECK(c.transport.now()==now && c.sent==city::Capital::count(phase,0) &&
        b.sent==city::Capital::count(phase,Crossing::return_at));
    CHECK(c.returning()==(phase>Crossing::return_at));
    CHECK(c.blocked()==(phase>Crossing::close_at && phase<=Crossing::reopen_at));
    extract(w,out,id,no_link,true,4,&poses);
    auto& f=*out.capital;
    const auto& m=out.team;
    CHECK(f.tick==now && f.residents()==40'000);
    CHECK(out.closed==f.closed && out.agents.empty() && out.local.tick==now);
    CHECK(out.local.agents+4*Crossing::requests==population*2/5 && out.local.focus.agents.begin>=400'000);
    CHECK(out.regions.tick==now && out.regions.population==population);
    CHECK(std::accumulate(out.regions.residents.begin(),out.regions.residents.end(),out.regions.in_transit)==population);
    CHECK(f.active.size()+out.arrived==out.sent && f.active.size()==c.transport.counts().total());
    CHECK(f.active.size()==(c.returning()?b.sent-b.arrived:c.sent-c.delivered));
    auto& p=c.local[id];
    CHECK(p.home==w.capital->door(id,false).node && p.target==w.capital->door(id,true).node);
    CHECK(out.track.home==(c.returning()?p.target:p.home) && out.track.target==(c.returning()?p.home:p.target));
    CHECK(out.track.start==today+p.start+(c.returning()?Crossing::return_at:0));
    CHECK(f.watch==id && f.team.id==id/4 && f.team.ticket==w.freight[0].ticket(id));
    CHECK(m.time==now && m.id==id/4 && m.slots==population/4);
    U64 produced=0,last=0;
    U32 joined=0;
    for (U32 k=id/4*4;k<id/4*4+4;++k) {
        auto& member=c.local[k];
        CHECK(member.home==p.home && member.target==p.target);
        auto finish=member.finish;
        if (finish>=now || finish<today) continue;
        ++joined;
        produced+=now-finish-1;
        last=std::max(last,finish+1);
    }
    CHECK(m.arrived==joined && m.value==std::min(produced,m.target));
    if (produced>=m.target) CHECK(joined==4 && m.finish==now-(produced-m.target)/4 && m.finish>last);
    else CHECK(!m.finish);
    if (c.returning()) {
        CHECK(w.freight[0].received==100'000*(1+today/Crossing::cycle) && !out.track.ticket);
        CHECK(m.finish>today && m.finish<=today+Crossing::return_at);
    }
    U32 queued=0;
    for (const auto& stride:f.active) {
        const auto k=stride.id;
        auto j=c.transport.find(k);
        CHECK(j && k<40'000 && (j->stage==Stage::queued)==stride.queued());
        CHECK(bool(w.freight[0].ticket(k))==!c.returning());
        auto& local=c.local[k];
        CHECK(j->request.origin==(c.returning()?local.target:local.home));
        CHECK(j->request.destination==(c.returning()?local.home:local.target));
        queued+=stride.queued();
    }
    CHECK(queued==f.count.queued);
    if (auto active=f.find(id)) {
        CHECK(out.track.wait==active->waited && out.track.finish==UINT64_MAX);
    }
}
}

int main() {
    using namespace lab;
    Executor one(1),many(4);
    auto reference=std::make_unique<Scenario>();
    reference->initialize(population,4,2,one,true,1,1,true,true,true);
    auto run=std::make_unique<Scenario>();
    run->initialize(population,4,2,many,true,1,1,true,true,true);
    auto shared=reference->capital;
    CHECK(reference->cities.front().transport.network().stats().direction_tables==0);
    CHECK(run->cities.front().transport.network().stats().direction_tables==2);
    city::StreetCapture poses(*shared);
    TrafficFrame frame;
    U64 checked=0;
    for (const auto end:{1u,100u,101u,110u,610u,1300u,1301u,2200u,3000u,3001u,3166u,
            3700u,5999u,6000u,6001u,6110u,9195u,12'000u}) {
        while (run->calendar.now()<end) {
            run->step(many);
            reference->step(one);
            CHECK(run->workshops->signature()==reference->workshops->signature());
            auto& a=run->cities.front();
            auto& b=reference->cities.front();
            CHECK(a.digest==b.digest && a.back->digest==b.back->digest && a.delivered==b.delivered);
            CHECK(a.transport.counts().total()==b.transport.counts().total());
            CHECK(run->freight[0].received==reference->freight[0].received);
        }
        auto& sim=run->cities.front().transport;
        CHECK(sim.network().stats().active_tables==1);
        if (end==110 || end==3166) CHECK(sim.network().stats().direction_queries>0);
        std::vector<const Journey*> active;
        sim.journey_refs(active);
        const auto id=active.empty()?sample_trip:static_cast<U32>(active[active.size()/2]->request.id);
        verify(*run,poses,frame,id);
        if (end==110 || end==1301 || end==3000 || end==3166 || end==6001 || end==9195 || end==12'000) {
            auto copy=run->snapshot(&many);
            auto expected=encode(copy);
            CHECK(expected==encode(reference->snapshot()));
            auto next=restore(expected);
            CHECK(next->cities.front().transport.network().stats().active_tables==1);
            CHECK(expected==encode(next->snapshot(&many)));
            checked+=expected.size();
            verify(*next,poses,frame,id);
            run=std::move(next);
            if (end==3000) {
                auto& image=copy.cities.front();
                auto& totals=image.freight->totals;
                auto original=totals;
                ++totals[2];
                THROWS_AS(std::runtime_error,restore(encode(copy)));
                totals=original;
                --totals[3];
                THROWS_AS(std::runtime_error,restore(encode(copy)));
                totals=original;
                // Real ticket and valid checksum, but an impossible
                // instant arrival between two distinct doors.
                auto& q=run->cities.front().local[capital_trip];
                CHECK(q.home!=q.target);
                image.pairs[capital_trip*2]=q.start;
                image.pairs[capital_trip*2+1]=0;
                THROWS_AS(std::runtime_error,restore(encode(copy)));
            }
            if (end==6001) {
                // An undelivered worker must still have yesterday's receipt.
                auto& cols=copy.cities.front().pairs;
                cols[capital_trip*2]=UINT64_MAX;
                cols[capital_trip*2+1]=0;
                THROWS_AS(std::runtime_error,restore(encode(copy)));
            }
            if (end==12'000) {
                const auto& q=run->cities.front().local[capital_trip];
                auto& cols=copy.cities.front().home->pairs;
                cols[capital_trip*2]=Crossing::cycle+Crossing::return_at+q.start;
                cols[capital_trip*2+1]=0;
                THROWS_AS(std::runtime_error,restore(encode(copy)));
            }
            if (end==3166) {
                auto& home=*copy.cities.front().home;
                auto saved=home.stats;
                ++home.stats[1];
                THROWS_AS(std::runtime_error,restore(encode(copy)));
                home.stats=saved;
                home.pairs[id*2]=end-1;
                THROWS_AS(std::runtime_error,restore(encode(copy)));
            }
        }
    }
    CHECK(run->audit(2)==reference->audit(2));
    CHECK(run->freight[0].delivered==80'000 && run->freight[0].received==200'000);
    CHECK(run->cities.front().back->arrived==40'000);
    std::cout<<"capital_rows="<<population<<" checkpoints=7 days=2 compared_bytes="<<checked
             <<" homeward=80000 result=PASS\n";
}
