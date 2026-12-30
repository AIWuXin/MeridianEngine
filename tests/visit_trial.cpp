#include "check.hpp"
#include "../labs/visit_trial.hpp"

namespace {
using namespace lab::visits;
void drain(Trial& trial) {
    while (trial.running()) {
        CHECK(trial.now()<4096);
        trial.step();
    }
    CHECK(trial.original.flow.now()==trial.plan.flow.now());
}
}
int main() {
    const auto grid=Lattice::rectangle(19,1);
    Field original(grid.size(),{1,false});
    original[0].terminal=true;
    Field changed=original;
    changed[18].terminal=true;
    Trial trial(grid,original,{1,3,6,9,12,15,17});
    CHECK(trial.demand.size()==112);
    CHECK(trial.original.flow.counts()==trial.plan.flow.counts());
    trial.advance(.5);
    CHECK(trial.now()==5 && trial.plan.flow.counts().total());
    trial.paused=true;
    trial.advance(.5);
    CHECK(trial.now()==5);
    const auto after=trial.score(changed),before=trial.score(original);
    CHECK(after<before && !before.remaining && !after.remaining && after.wait<before.wait);
    CHECK(trial.now()==5 && trial.original.flow.snapshot().visits==trial.plan.flow.snapshot().visits);
    trial.revise(changed);
    CHECK(trial.now()==5 && trial.revised_at==5 && trial.edits==1);
    trial.paused=false;
    drain(trial);
    CHECK(trial.original.outcome()==before && trial.plan.outcome()<before);
    CHECK(!trial.plan.flow.counts().total() && trial.plan.served_at[18]);
    trial.restart();
    CHECK(!trial.now() && trial.replays==1 && !trial.paused);
    drain(trial);
    CHECK(trial.original.outcome()==before && trial.plan.outcome()==after);
    // A finished comparison repeats from zero after the next edit.
    trial.revise(original);
    CHECK(!trial.now() && trial.replays==2);
    drain(trial);
    CHECK(trial.original.outcome()==trial.plan.outcome());
    // Losing every path holds the cohort. Reopening the site keeps the
    // accumulated delay of every queued resident and doesn't clone a wave.
    Field closed=original;
    closed[0].terminal=false;
    trial.revise(closed);
    drain(trial);
    CHECK(trial.plan.flow.counts().stalled==trial.demand.size());
    CHECK(trial.plan.completed==0 && !trial.running());
    const auto at=trial.now(),delay=trial.plan.waiting;
    trial.revise(changed);
    CHECK(trial.now()==at && trial.plan.waiting==delay);
    drain(trial);
    CHECK(trial.original.outcome()==before && trial.plan.completed==trial.demand.size());
    CHECK(trial.plan.waiting>delay && trial.plan.walking==after.elapsed-after.wait);
    THROWS_AS(std::runtime_error,Trial(grid,original,{}));
    THROWS_AS(std::runtime_error,Trial(grid,original,{19}));
}
