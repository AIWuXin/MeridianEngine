// Local paired experiment. Only the four actual city networks, their
// deliveries and the 7.5 million work meters are needed here.
#include "capital.hpp"
#include "workshops.hpp"

namespace {
using namespace lab;
constexpr U32 city_count=4,groups=7'500'000,teams=city_count*Crossing::requests/4;
struct Trial {
    Workshops jobs;
    proof::Production events;
    Samples all,independent,collaboration;
    U64 hits{},joins{};
    void step(Tick now,std::span<const Crossing> cities) {
        Stopwatch timer;
        jobs.step(now,cities,nullptr,&events);
        const auto cost=timer.ms();
        all.add(cost);
        hits+=events.hits.size();
        joins+=events.joins.size();
        if ((now-1)%Crossing::cycle>=Crossing::return_at) {
            // The last possible team finish is before 2200+ceil(2540/4).
            // The entire second half contains only independent completions.
            require(events.joins.empty(),"late join during return");
            for (const auto& h:events.hits)
                require(h.id>=city_count*25'000 || h.id%25'000>=10'000,"team work during return");
            independent.add(cost);
        } else collaboration.add(cost);
    }
    void report(U32 mode,U32 day) {
        std::cout<<"variant="<<mode<<" day="<<day<<" completions="<<hits
                 <<" rate_changes="<<joins<<" ordered="<<jobs.ordered_batches()
                 <<" sorted="<<jobs.sorted_batches()<<" signature="<<jobs.signature()<<'\n';
        all.print("all_orders");
        independent.print("fixed_only");
        collaboration.print("with_attendance");
        all.data.clear();
        independent.data.clear();
        collaboration.data.clear();
    }
};
} // namespace

int main(int argc,char** argv) try {
    using namespace lab;
    const U32 days=argc>1?number(argv[1],1,10):5;
    const U32 layout=argc>2?number(argv[2],1,2):1;
    require(argc<=3,"usage: production days layout");
    std::cout<<"production groups="<<groups<<" independent="<<groups-teams<<" teams="<<teams
             <<" days="<<days<<" layout="<<layout<<" event_log=1"<<std::endl;
    auto plan=city::Capital::reference();
    std::vector<Crossing> cities;
    cities.push_back(plan->create());
    for (U32 i=1;i<city_count;++i) cities.emplace_back(42+i);
    std::vector<Shipments> freight(city_count);
    std::array<Trial,4> trials;
    for (U32 i=0;i<trials.size();++i) {
        auto& t=trials[i];
        t.jobs.initialize(layout,groups,city_count);
        t.jobs.methods((i&1)!=0,(i&2)!=0);
    }
    for (Tick t=0;t<Tick{days}*Crossing::cycle;++t) {
        const auto phase=t%Crossing::cycle;
        for (U32 i=0;i<city_count;++i) {
            auto& c=cities[i];
            if (t && phase==0) c.edit(false);
            if (phase==Crossing::close_at) c.edit(true);
            const auto from=c.sent;
            const auto delivered=c.step(false);
            freight[i].step(c,from,delivered);
            for (auto& trial:trials) trial.jobs.receive(i,delivered);
        }
        // Rotate first place every tick to share cache and preemption effects.
        for (U32 i=0;i<trials.size();++i) trials[(t+i)%trials.size()].step(t+1,cities);
        const auto& ref=trials.front();
        for (U32 i=1;i<trials.size();++i) {
            const auto& actual=trials[i];
            require(ref.events.hits==actual.events.hits && ref.events.joins==actual.events.joins &&
                    ref.jobs.signature()==actual.jobs.signature(),"work event divergence");
        }
        if (phase+1==Crossing::cycle) {
            const auto day=static_cast<U32>((t+1)/Crossing::cycle);
            for (U32 i=0;i<trials.size();++i) trials[i].report(i,day);
            std::cout.flush();
        }
    }
    const auto end=Tick{days}*Crossing::cycle;
    for (const auto& t:trials) {
        require(t.hits==U64{days}*groups && t.jobs.audit(end,cities,freight)==trials[0].jobs.signature(),
                "work counters differ");
    }
    trials.back().jobs.report();
    memory();
    std::cout<<"differences=0 result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
