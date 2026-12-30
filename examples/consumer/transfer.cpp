#include <meridian/local_transit.hpp>
#include <iostream>

// The host keeps the global identity map. Both solvers use the same local
// ids and absolute clock. Transfer ownership only after restore succeeds.
int main() {
    using namespace meridian;
    LocalTransit local(3,{{0,1,{3,1}},{1,2,{2,1}}},16,{{{0,5,{0}}}});
    for (auto id:{12u,11u,10u}) if (!local.submit({id,0,2})) return 1;
    if (!local.step().empty() || local.queue_size(0)!=2) return 2;

    // An edit applies to future admissions. The first departure remains
    // due at 3 even after the trip time changes from 3 to 4.
    local.change(0,{4,1});
    Transit general(1,{});
    if (!general.restore(local.snapshot()) || general.now()!=1) return 3;
    auto position=general.queue_position(11);
    if (!position || position->entry!=5 || position->ahead) return 4;
    if (!general.skip_to(3) || !general.step().empty()) return 5;
    if (!general.skip_to(5)) return 6;
    const auto first=general.step();
    if (first.size()!=1 || first[0]!=Arrival{10,0,5,0,2}) return 7;

    // A waiting trip and an occupied edge survive the second handoff.
    if (!local.restore(general.snapshot()) || local.now()!=6 ||
        local.queue_size(0)!=1 || local.counts().moving!=1) return 8;
    unsigned done=1;
    while (local.counts().total()) {
        if (!local.skip_to(local.next_action())) return 9;
        for (auto a:local.step()) {
            if (a!=Arrival{10u+done,0,6u+done*5,done*5,2}) return 10;
            ++done;
        }
    }
    std::cout<<"completed="<<done<<" through="<<local.now()-1<<'\n';
    return done==3 && local.now()==17?0:11;
}
