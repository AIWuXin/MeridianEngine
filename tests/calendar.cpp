#include "check.hpp"
#include <meridian/calendar.hpp>
#include <meridian/executor.hpp>
#include <algorithm>
#include <random>
#include <stdexcept>

using namespace meridian;
using U32=std::uint32_t;

int main() {
    {
        Calendar queue(5,7);
        std::vector<Event> batch{{13,0,3,1,77},{12,0,5,1,91}};
        auto saved=batch;
        CHECK(!queue.push_owned(batch) && batch==saved && !queue.size());
        batch.front().tick=12;
        auto* original=batch.data();
        CHECK(queue.push_owned(batch) && batch.empty());
        CHECK(queue.skip_to(12) && queue.pop(batch));
        CHECK(batch.size()==2 && batch.data()==original && batch.front().source==3);
        CHECK(!queue.push_owned(batch) && batch.size()==2);
        CHECK(queue.push({16,1,1,1,1}));
        for (auto& e:batch) e.tick=16;
        CHECK(queue.push_owned(batch) && batch.empty() && queue.size()==3);
        CHECK(queue.skip_to(16) && queue.pop(batch));
        CHECK(batch.size()==3 && batch.back().phase==1);
    }
    Executor pool(4);
    std::mt19937 rng(118);
    constexpr U32 count=70'003;
    Calendar due(0,19);
    std::vector<Event> rows(count),result;
    for (U32 i=0;i<count;++i) rows[i]={0,4,i,1,i+90};
    rows[57].source=58;
    std::shuffle(rows.begin(),rows.end(),rng);
    CHECK(due.push(rows));
    CHECK(!due.pop(result,&pool) && due.now()==0 && result.empty());
    CHECK(due.last_sort().direct && due.size()==count);
    CHECK(due.cancel({0,4,58,1,0})==2);
    CHECK(due.push({0,4,57,1,147}) && due.push({0,4,58,1,148}));
    CHECK(due.pop(result,&pool) && result.size()==count);
    for (U32 i=0;i<count;++i) CHECK(result[i]==Event{0,4,i,1,i+90});
    for (U32 tick=1;tick<41;++tick) {
        for (U32 i=0;i<count;++i) rows[i]={tick,4,count-1-i,1,i+90};
        CHECK(due.push(rows));
        CHECK(due.pop(result,&pool) && result.size()==count);
        CHECK(due.last_sort().blocks>=2);
        const auto cap=due.storage();
        CHECK(cap.slots==0 && cap.spare>=sizeof(Event)*count);
        CHECK(cap.bytes()<sizeof(Event)*count*3);
        for (U32 i=0;i<count;++i) CHECK(result[i].payload==count-1-i+90);
    }
    CHECK(due.push({1000,1,1,0,13}) && due.push({44,1,1,0,18}));
    auto state=due.snapshot();
    due.release_idle();
    CHECK(due.storage().spare==0 && due.storage().sorting==0);
    CHECK(due.snapshot()==state);
    for (auto e:state) {
        CHECK(due.skip_to(e.tick) && due.pop(result,&pool));
        CHECK(result.size()==1 && result.front()==e);
    }
    due.release_idle();
    CHECK(due.storage().bytes()==0);
    CHECK(due.skip_to(UINT64_MAX));
    THROWS_AS(std::overflow_error,due.pop(result,&pool));
}
