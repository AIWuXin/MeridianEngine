#include "scenario.hpp"
#include <numeric>

namespace {
using namespace lab;
struct Record {
    Tick first=UINT64_MAX,admission=UINT64_MAX;
    U32 span=UINT32_MAX,queued=0;
    TicketId ticket{};
    Tick arrival{},wait{};
};
struct Trial {
    U64 plan{},rows{},regions{},stock{},outbound{},homeward{},jobs{},wait{},queue_ticks{},control{};
    daily::Totals rural{};
    std::vector<Record> record=std::vector<Record>(Crossing::requests);
    std::vector<Tick> done=std::vector<Tick>(Crossing::requests/4);
    std::vector<U64> target=std::vector<U64>(Crossing::requests/4);
    U32 main{},north{},late{},at_close{},along{};
};

// The absent command is the only changed input. No graphics, pre-selected
// witness, path forecast or replay shortcut can affect the comparison.
Trial run(U32 rows,bool close) {
    Trial result;
    Executor pool(4);
    Scenario world;
    world.initialize(rows,4,1,pool,true,rows==30'000'000?2:1,1,true,true,true);
    if (!close) require(world.calendar.cancel({Crossing::close_at,0,0,0,1})==1,"missing ban");
    const auto& c=world.cities.front();
    const auto& bridge=c.back->bridges;
    const auto& f=world.freight.front();
    result.plan=world.capital->roster;
    std::vector<const Journey*> queued;
    Stopwatch clock;
    for (U32 k=0;k<Crossing::cycle;++k) {
        world.step(pool);
        if (k==Crossing::close_at) result.at_close=static_cast<U32>(c.in_flight_at_close);
        if (k>=Crossing::return_at || c.transport.counts().total()==0) continue;
        result.queue_ticks+=c.transport.counts().queued;
        c.transport.journey_refs(queued);
        for (auto* trip:queued) {
            const auto& j=*trip;
            if (j.stage==Stage::moving && j.entered!=k) continue;
            auto it=std::find(bridge.begin(),bridge.end(),j.link);
            if (it==bridge.end()) continue;
            auto span=static_cast<U32>(it-bridge.begin());
            auto id=static_cast<U32>(j.request.id);
            auto& r=result.record[id];
            auto ticket=f.ticket(id);
            require(ticket && f.lookup(ticket) && f.lookup(ticket)->origin.source==id,
                    "unbacked bridge transit");
            r.ticket=ticket;
            if (j.stage==Stage::queued) {
                if (!r.queued) r.first=k;
                ++r.queued;
            } else {
                require(j.stage==Stage::moving && r.admission==UINT64_MAX && j.due==k+4 &&
                    (!close || span>=2 || k<Crossing::close_at || k>=Crossing::reopen_at),
                    "bridge admission outside policy");
                r.admission=k;
                r.span=span;
                if (span<2) ++result.main;
                else ++result.north;
            }
        }
        queued.clear();
    }
    result.along=static_cast<U32>(c.peak_queue);
    result.outbound=c.digest;
    result.homeward=c.back->digest;
    result.stock=f.received;
    result.wait=c.wait_total;
    result.rows=world.population.audit(1);
    result.regions=world.districts->signature();
    result.rural=world.settlements->totals();
    result.jobs=world.workshops->signature();
    for (U32 i=1;i<4;++i)
        result.control=mix64(result.control+world.cities[i].digest+world.freight[i].audit());
    for (U32 id=0;id<c.requests;++id) {
        auto& record=result.record[id];
        record.arrival=c.local[id].finish;
        record.wait=c.local[id].wait;
        require(!f.ticket(id) && record.wait>=record.queued &&
            (record.admission==UINT64_MAX || record.arrival>=record.admission+4),"unsettled trip");
        if (id%4) continue;
        auto team=world.workshops->describe(c,id);
        U64 sum=team.target;
        for (U32 k=id;k<id+4;++k) sum+=c.local[k].finish+1;
        require(team.arrived==4 && team.finish==(sum+3)/4 && team.finish<=Crossing::return_at,
                "bad work meter");
        result.done[id/4]=team.finish;
        result.target[id/4]=team.target;
        result.late+=team.finish>team.due;
    }
    auto digest=world.audit(1);
    require(result.queue_ticks==result.wait && result.stock==100'000 &&
            f.delivered==Crossing::requests && c.back->arrived==Crossing::requests,"unbalanced day");
    std::cout<<"close="<<close<<" rows="<<rows<<" plan="<<result.plan<<" main="<<result.main
        <<" north="<<result.north<<" on_closed_link="<<result.at_close<<" resident_wait="<<result.wait
        <<" peak_queue="<<result.along<<" late_teams="<<result.late<<" outbound="<<result.outbound
        <<" homeward="<<result.homeward<<" receipt_units="<<result.stock<<" work="<<result.jobs
        <<" digest="<<digest<<" trial_ms="<<clock.ms()<<std::endl;
    return result;
}
}
int main(int argc,char** argv) try {
    using namespace lab;
    const U32 rows=argc>1?number(argv[1],600'000,30'000'000):600'000u;
    const auto open=run(rows,false);
    const auto shut=run(rows,true);
    require(open.rows==shut.rows && open.plan==shut.plan && open.control==shut.control &&
            open.regions==shut.regions && open.rural==shut.rural && open.homeward==shut.homeward &&
            open.main>shut.main && open.north<shut.north && open.stock==shut.stock &&
            open.outbound!=shut.outbound && open.jobs!=shut.jobs,"failed single-edit experiment");
    U32 delayed=0,earlier=0,missed=0,recovered=0,witness=UINT32_MAX;
    U64 lag=0;
    for (U32 i=0;i<open.done.size();++i) {
        auto a=open.done[i],b=shut.done[i];
        delayed+=b>a;
        earlier+=b<a;
        recovered+=b<=800 && a>800;
        if (a>800 || b<=800) continue;
        ++missed;
        for (U32 k=4*i;k<4*i+4;++k) {
            auto& x=open.record[k];
            auto& y=shut.record[k];
            if (x.span>=2 || y.span<2 || y.span>=4 || !y.queued || y.first<100) continue;
            if (b-a>lag) {lag=b-a;witness=k;}
        }
    }
    require(witness<Crossing::requests && missed+open.late==shut.late+recovered,"no changed team");
    auto shared=city::Capital::reference();
    std::cout<<"unchanged_teams="<<open.done.size()-delayed-earlier<<" delayed="<<delayed<<" earlier="<<earlier
        <<" newly_late="<<missed<<" recovered="<<recovered<<" same_rural=1 same_other_cities=1"
        <<" same_regional=1 same_households=1 same_return=1\n";
    for (auto* t:{&open,&shut}) {
        auto& r=t->record[witness];
        std::cout<<"case_closed="<<(t==&shut)<<" global_row="<<witness<<" team_id="<<witness/4
            <<" house="<<shared->door(witness,false).plot<<" job="<<shared->door(witness,true).plot
            <<" leaves="<<witness/200<<" ticket="<<r.ticket<<" span="<<r.span
            <<" first_wait="<<(r.first==UINT64_MAX?0:r.first)<<" bridge_wait="<<r.queued
            <<" admitted="<<r.admission<<" arrival="<<r.arrival<<" total_wait="<<r.wait
            <<" complete="<<t->done[witness/4]<<" deadline=800"
            <<" target="<<t->target[witness/4];
        for (U32 k=0;k<4;++k)
            std::cout<<" member_"<<k<<"="<<t->record[witness/4*4+k].arrival;
        std::cout<<'\n';
    }
    std::cout<<"team_delay="<<lag<<" result=PASS\n";
    memory();
} catch (const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
