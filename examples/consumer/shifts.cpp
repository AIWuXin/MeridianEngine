#include <meridian/matching.hpp>
#include <meridian/scheduled.hpp>
#include <meridian/transit.hpp>
#include <iostream>
#include <utility>
#include <vector>

// A frozen application list, three people and two single-seat destinations.
// The second applicant displaces the first one. Only the final assignment
// is allowed to submit real journeys and consume capacity.
int main() {
    using namespace meridian;
    MatchInput choices{{1,1},{0,2,3,4},{{0,3},{1,1},{0,1},{1,2}}};
    ScheduledTask<Matching> plan(0,3,[input=std::move(choices)](WorkPermit& permit) mutable {
        Matching m(std::move(input));
        while (!m.finished() && permit.acquire()) m.advance(1);
        return m;
    });

    Transit travel(3,{{0,1,{2,1}},{1,2,{1,1}}});
    std::vector<Arrival> actual;
    for (Tick t=0;t<8;++t) {
        if (plan.pending()) {
            auto ready=plan.advance(t);
            if (ready.has_value()!=(t==3)) return 1;
            if (ready) {
                if (!ready->finished() || ready->stats().proposals!=4) return 2;
                auto result=ready->assignments();
                if (result.size()!=3 || result[0]!=1 || result[1]!=0 || result[2]!=unmatched)
                    return 3;
                // In a live application, also validate the entity handles
                // and the capacity revision captured when the task began.
                for (std::uint32_t i=0;i<result.size();++i) {
                    if (result[i]==unmatched) continue;
                    if (!travel.submit({i+1,0,result[i]+1})) return 4;
                }
            }
        }
        for (const auto& arrival:travel.step()) {
            actual.push_back(arrival);
            std::cout<<"id="<<arrival.id<<" start="<<arrival.start<<" wait="<<arrival.waited
                     <<" finish="<<arrival.finish<<'\n';
        }
    }
    // The first person has two hops. Both arrive on the same tick.
    return actual==std::vector<Arrival>{{1,3,6,0,2},{2,3,6,1,1}} ? 0 : 5;
}
