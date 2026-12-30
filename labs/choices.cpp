#include "commute.hpp"

namespace {
using namespace lab;
using namespace lab::commute;
struct Report {
    U64 proposals{},displaced{},favored{},changed{},wait{},late{},received{},digest{};
    bool operator==(const Report&) const=default;
};
std::vector<Report> experiment(const CostRows& cost,U32 days,bool learn,bool verify,
                               U32 lanes,U32 budget) {
    Executor pool(lanes);
    CostRows observations(applicants);
    std::vector<U32> previous(applicants,unmatched);
    std::vector<Report> log;
    Samples ranking,preparing,round,dispatch;
    for (U32 day=0;day<days;++day) {
        Crossing city(42);
        Shipments shipments;
        Stopwatch setup;
        auto profile=rank(pool,city,cost,observations);
        ranking.add(setup.ms());
        Stopwatch prepare;
        Matching allocation(std::move(profile));
        preparing.add(prepare.ms());
        bool resumed=false;
        while (!allocation.finished()) {
            Stopwatch timer;
            const auto consumed=allocation.advance(budget);
            round.add(timer.ms());
            require(consumed && consumed<=budget,"proposal budget invalid");
            if (verify && !resumed && allocation.stats().proposals>applicants/3) {
                Matching replay(allocation.input());
                replay.advance(allocation.stats().proposals);
                require(replay.stats()==allocation.stats() &&
                    std::ranges::equal(allocation.assignments(),replay.assignments()),
                    "allocation replay diverged");
                allocation=std::move(replay);
                resumed=true;
            }
        }
        const auto stats=allocation.stats();
        require(stats.assigned==applicants && !stats.pending,"applicants missing");
        Report result{stats.proposals,stats.displacements};
        std::array<U32,destinations> used{};
        for (U32 i=0;i<applicants;++i) {
            const auto r=allocation.assignments()[i];
            require(r<destinations && ++used[r]<=quotas[r],"overbooking");
            city.local[i].target=destination(r);
            result.favored+=allocation.tried(i)==1;
            result.changed+=day && previous[i]!=r;
            result.digest=mix64(result.digest+draw(i,r,day,allocation.tried(i)));
            previous[i]=r;
        }
        for (U32 r=0;r<destinations;++r) require(used[r]==allocation.filled(r),"wrong occupancy");
        require(!day || learn || !result.changed,"unchanged preferences changed results");

        // Commit only the final assignments. The queue and both shipment
        // legs are driven by the actual trip until its arrival is observed.
        const bool closure=day%3!=2;
        for (U32 tick=0;city.delivered<applicants;++tick) {
            require(tick<2000,"unfinished rush");
            const auto from=city.sent;
            Stopwatch timer;
            const auto done=city.step(closure);
            shipments.step(city,from,done);
            dispatch.add(timer.ms());
            if (verify && tick==109)
                require(city.transport.restore(city.transport.snapshot()),"transit restore");
        }
        if (learn) {
            pool.run(applicants,1024,[&](U32,Range rows) {
                for (U32 i=rows.begin;i<rows.end;++i) {
                    const auto r=previous[i];
                    const auto& trip=city.local[i];
                    remember(observations[i],r,trip.finish-trip.start,cost[trip.home][r]);
                }
            });
        }
        result.wait=city.wait_total;
        result.late=shipments.late_count;
        result.received=shipments.received;
        result.digest=mix64(result.digest+shipments.audit()+city.digest);
        require(result.received==100000 && shipments.delivered==applicants &&
            !city.transport.counts().total(),"incomplete settlement");
        if (!verify) {
            std::cout<<"learn="<<learn<<" day="<<day+1<<" closure="<<closure
                <<" proposals="<<result.proposals<<" displaced="<<result.displaced
                <<" first_choice="<<result.favored<<" changed="<<result.changed
                <<" wait="<<result.wait<<" late="<<result.late<<" units="<<result.received
                <<" digest="<<result.digest<<'\n';
        }
        log.push_back(result);
    }
    if (learn && !verify) {
        ranking.print("score_rows");
        preparing.print("validate_and_prepare");
        round.print("proposal_slice");
        dispatch.print("transport_and_ledger");
    }
    return log;
}
} // namespace

int main(int argc,char** argv) try {
    using namespace lab;
    const U32 days=argc>1?number(argv[1],2,360):6;
    const auto budget=argc>2?number(argv[2],1,applicants*destinations):4096u;
    Stopwatch timer;
    auto cost=distances();
    std::cout<<"applicants="<<applicants<<" alternatives="<<destinations
             <<" seats="<<std::accumulate(quotas.begin(),quotas.end(),0u)
             <<" days="<<days<<" proposals_per_slice="<<budget
             <<" free_flow_setup_ms="<<timer.ms()<<std::endl;
    auto fixed=experiment(cost,days,false,false,1,budget);
    auto dynamic=experiment(cost,days,true,false,4,budget);
    auto check=experiment(cost,days,true,true,1,1733);
    require(dynamic==check && dynamic.front()==fixed.front() && dynamic.at(1).changed &&
        dynamic.at(1).digest!=fixed.at(1).digest,"feedback or replay failure");
    U64 changed=0;
    for (auto& entry:dynamic) changed+=entry.changed;
    std::cout<<"changed_total="<<changed<<" visits="<<U64{applicants}*days
             <<" replay_lanes=1 replay_budget=1733 final_digest="<<dynamic.back().digest
             <<" result=PASS\n";
    memory();
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
