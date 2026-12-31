#include "check.hpp"
#include <meridian/scheduled.hpp>
#include <meridian/matching.hpp>
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <latch>
#include <memory>

using namespace meridian;

void timing() {
    std::atomic<unsigned> counter=0;
    auto invalid=[](WorkPermit&){return 1;};
    THROWS_AS(std::invalid_argument,ScheduledTask<int>(3,3,invalid));
    THROWS_AS(std::invalid_argument,ScheduledTask<int>(4,3,invalid));
    std::latch two(1);
    ScheduledTask<unsigned> job(10,15,[&](WorkPermit& permit){
        for (unsigned i=0;i<100;++i) {
            CHECK(permit.acquire());
            ++counter;
            if (i==1) two.count_down();
        }
        return counter.load();
    });
    CHECK(job.pending() && !job.ready() && job.now()==10 && job.due()==15);
    CHECK(!job.advance(10) && !counter);
    CHECK(!job.advance(12));
    two.wait();
    CHECK(counter==2 && !job.advance(12));
    THROWS_AS(std::out_of_range,job.advance(11));
    THROWS_AS(std::out_of_range,job.advance(16));
    CHECK(job.now()==12 && counter==2);
    CHECK(job.advance(15)==100u && counter==100 && !job.pending() && !job.ready());
    THROWS_AS(std::logic_error,job.advance(15));
}

void pump_wait() {
    // A test signal gates completion, with a timeout so a broken callback
    // fails instead of hanging on task destruction.
    using namespace std::chrono_literals;
    for (unsigned trial=0;trial<4;++trial) {
        std::promise<void> signal;
        auto released=signal.get_future();
        ScheduledTask<int> task(0,3,[&](WorkPermit& credit) {
            for (unsigned i=0;i<4;++i) CHECK(credit.acquire());
            if (released.wait_for(5s)!=std::future_status::ready) throw std::runtime_error("test timeout");
            if (trial==3) throw std::overflow_error("worker failed");
            return 71;
        });
        unsigned calls=0;
        THROWS_AS(std::invalid_argument,task.advance_wait(2,0ms,[]{}));
        CHECK(task.now()==0 && !task.advance_wait(2,1ms,[&]{++calls;}) && !calls);
        auto visit=[&] {
            CHECK(task.now()==3 && task.pending());
            THROWS_AS(std::logic_error,task.advance(3));
            THROWS_AS(std::logic_error,task.advance_wait(3,1ms,[]{}));
            if (++calls==1) {
                signal.set_value();
                if (trial==1) throw std::invalid_argument("presentation failed");
                if (trial==2) task.cancel();
            }
        };
        switch (trial) {
            case 0: CHECK(task.advance_wait(3,1ms,visit)==71); break;
            case 1:
                THROWS_AS(std::invalid_argument,task.advance_wait(3,1ms,visit));
                CHECK(task.pending() && task.advance(3)==71);
                break;
            case 2: THROWS_AS(std::logic_error,task.advance_wait(3,1ms,visit)); break;
            case 3: THROWS_AS(std::overflow_error,task.advance_wait(3,1ms,visit)); break;
        }
        CHECK(calls && !task.pending());
    }
}

void lifecycle() {
    using Ptr=std::unique_ptr<unsigned>;
    std::latch finish(1);
    ScheduledTask<Ptr> ready(UINT64_MAX-4,UINT64_MAX,
        [value=std::make_unique<unsigned>(42),&finish](WorkPermit&) mutable {
            finish.count_down();
            return std::move(value);
        });
    finish.wait();
    CHECK(!ready.advance(UINT64_MAX-1));
    auto result=ready.advance(UINT64_MAX);
    CHECK(result && *result && **result==42);

    ScheduledTask<int> broken(55,90,[](WorkPermit&)->int {
        throw std::runtime_error("staged failure");
    });
    CHECK(!broken.advance(89));
    THROWS_AS(std::runtime_error,broken.advance(90));
    CHECK(!broken.pending());

    for (auto destroy:{false,true}) {
        std::latch started(1);
        bool seen=false;
        {
            ScheduledTask<int> task(0,123,[&](WorkPermit& p){
                started.count_down();
                seen=!p.acquire() && p.cancelled();
                return -1;
            });
            started.wait();
            if (!destroy) {
                task.cancel();
                CHECK(!task.pending());
                THROWS_AS(std::logic_error,task.advance(1));
                task.cancel();
            }
        }
        CHECK(seen);
    }
}

void planning() {
    MatchInput input;
    input.capacity={400,250,25};
    for (unsigned i=0;i<1000;++i) {
        for (unsigned j=0;j<3;++j) input.choices.push_back({(i+j)%3,(1000-i)%47});
        input.offsets.push_back(static_cast<unsigned>(input.choices.size()));
    }
    Matching reference(input);
    reference.advance();
    for (auto budget:{1u,29u,5000u}) {
        ScheduledTask<Matching> solver(0,60,[data=input,budget](WorkPermit& p) mutable {
            Matching m(std::move(data));
            while (!m.finished() && p.acquire()) m.advance(budget);
            return m;
        });
        for (unsigned t=0;t<60;t+=7) CHECK(!solver.advance(t));
        auto answer=solver.advance(60);
        CHECK(answer && answer->stats()==reference.stats());
        CHECK(std::ranges::equal(answer->assignments(),reference.assignments()));
    }
}

void routes() {
    Transit live(3,{{0,1,{6,1}}});
    CHECK(live.submit({11,0,1}) && live.submit({12,0,1}));
    ScheduledTask<Transit> build(0,1,[](WorkPermit&){
        Transit network(3,{{0,1,{6,0}},{0,2,{1,1}},{2,1,{1,1}}});
        CHECK(network.route(0,1).via==1);
        return network;
    });
    CHECK(!build.advance(0) && live.step().empty());
    auto draft=build.advance(1);
    CHECK(draft && live.exchange_network(*draft));
    CHECK(live.step().empty() && live.find(11)->due==6 && live.find(12)->link==1);
    CHECK(live.step().empty());
    auto after=live.step();
    CHECK(after.size()==1 && after[0].id==12 && after[0].waited==1);
    CHECK(live.step().empty() && live.step().empty());
    CHECK(live.step().front().id==11);
}
int main() { timing(); pump_wait(); lifecycle(); planning(); routes(); }
