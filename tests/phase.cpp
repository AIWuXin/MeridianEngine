#include "check.hpp"
#include "../labs/ss_options.hpp"
#include "../labs/replay_check.hpp"
#include <array>
#include <future>
#include <latch>
#include <sstream>

namespace {
using namespace lab;
void differences() {
    proof::Difference compare{104,101,"100/0/1/0/1"};
    proof::StepLog a,b;
    a.wakes.resize(2);
    a.wakes[1].place=83;
    a.wakes[1].admissions.push_back({777,9,1,104,109});
    THROWS_AS(std::runtime_error,compare.events(a,b));
    THROWS_AS(std::runtime_error,compare.events(b,a));
    b.wakes={a.wakes[1]};
    compare.events(a,b); // one silent wake on the dense side
    b.wakes.front().admissions.front().due=110;
    b.wakes.front().admissions.push_back({778,9,1,104,109});
    try {
        compare.events(a,b);
        CHECK(false);
    } catch (const std::runtime_error& e) {
        const std::string line=e.what();
        for (const auto* field:{"version=1","seed=464384013","divergence_tick=104","checkpoint=101",
             "phase=admission","object=83","index=0","field=3","expected=109","actual=110",
             "recent_input=100/0/1/0/1","subject=777"}) CHECK(line.find(field)!=std::string::npos);
    }
}
std::string canonical(const Scenario::Frozen& image) {
    std::ostringstream raw(std::ios::binary);
    ArchiveWriter w(raw,image.header);
    image.save(w);
    w.finish();
    return raw.str();
}
void phase_barriers(bool registered) {
    THROWS_AS(std::runtime_error,Execution(4,4));
    Execution dispatch(4,2,registered);
    Executor serial(1);
    Scenario reference,trial;
    constexpr U32 rows=600'000;
    reference.initialize(rows,4,1,serial,true,1,1,true,true);
    trial.initialize(rows,4,1,dispatch.main,true,1,1,true,true);
    Methods{4,Methods::wheel|Methods::parallel_jobs}.apply(trial);
    const auto empty=canonical(reference.snapshot());
    // Either order at the boundary is legal. No mixture of old and new
    // state is legal. Both calls use the same main pool, gated by the world.
    std::latch release(2);
    auto saving=std::async(std::launch::async,[&] {
        release.arrive_and_wait();
        return trial.snapshot(&dispatch.main);
    });
    release.arrive_and_wait();
    dispatch.step(trial);
    auto image=saving.get();
    reference.step(serial);
    const auto first=canonical(reference.snapshot());
    CHECK(image.header.tick<=1 && canonical(image)==(image.header.tick?first:empty));
    CHECK(canonical(trial.snapshot())==first);

    while (trial.calendar.now()<Crossing::close_at) {
        dispatch.step(trial);
        reference.step(serial);
    }
    const Event key{Crossing::close_at,0,0,0,1};
    CHECK(trial.calendar.push(key));
    THROWS_AS(std::runtime_error,dispatch.step(trial));
    CHECK(trial.calendar.now()==Crossing::close_at && (!dispatch.side || !dispatch.side->active()));
    CHECK(trial.calendar.cancel(key)==2 && trial.calendar.push(key));
    dispatch.step(trial);
    reference.step(serial);
    const auto stable=trial.snapshot();
    const auto expected=canonical(reference.snapshot());
    CHECK(canonical(stable)==expected);

    // Deliberately violate Executor's single-dispatcher contract on the
    // main chain after the independent town job has started. Its drain
    // must precede propagation. No incomplete state can be published.
    THROWS_AS(std::logic_error,dispatch.main.run(1,1,[&](U32,Range) {dispatch.step(trial);}));
    CHECK((!dispatch.side || !dispatch.side->active()) && canonical(stable)==expected);
    THROWS_AS(std::runtime_error,trial.snapshot());
    THROWS_AS(std::runtime_error,dispatch.step(trial));
    std::istringstream stream(expected,std::ios::binary);
    ArchiveReader input(stream);
    auto next=Scenario::load(input);
    dispatch.attach(*next);
    dispatch.step(*next);
    reference.step(serial);
    CHECK(canonical(next->snapshot())==canonical(reference.snapshot()));
}
} // namespace
int main() try {
    differences();
    phase_barriers(false);
    phase_barriers(true);
    std::cout<<"first_difference=1 concurrent_capture=1 duplicate_retry=1 incomplete_rejected=1 result=PASS\n";
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
