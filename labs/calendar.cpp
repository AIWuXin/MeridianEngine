#include "metrics.hpp"
#include <meridian/calendar.hpp>
#include <meridian/executor.hpp>

// Sustained deadline bursts through the actual wheel, including validation,
// submission, parallel ordering, output transfer and buffer reuse.
int main(int argc,char** argv) try {
    using namespace lab;
    using namespace meridian;
    using U32=std::uint32_t;
    const auto count=argc>1?number(argv[1],1000,5'000'000):1'000'000;
    const auto lanes=argc>2?number(argv[2],1,16):4;
    const auto repeats=argc>3?number(argv[3],1,1000):16;
    const bool owned=argc>4 && number(argv[4],0,1);
    Executor pool(lanes);
    Calendar events;
    Samples queue,order,complete;
    std::vector<Event> input(count),out;
    std::vector<U32> ids(count);
    std::iota(ids.begin(),ids.end(),0u);
    for (U32 i=count;i>1;--i)
        std::swap(ids[i-1],ids[draw(195,i,3,0)%i]);
    std::size_t peak=0;
    double first=0;
    for (U32 tick=0;tick<=repeats;++tick) {
        for (U32 i=0;i<count;++i) input[i]={tick,2,ids[i],1,ids[i]^0x98123};
        auto* start=input.data();
        Stopwatch timer;
        require(owned?events.push_owned(input):events.push(input),"deadline submission");
        const auto submit=timer.ms();
        require(events.pop(out,&pool),"duplicate key");
        const auto elapsed=timer.ms();
        if (!tick) first=elapsed;
        else {
            queue.add(submit);
            order.add(elapsed-submit);
            complete.add(elapsed);
        }
        require(out.size()==count && events.size()==0 && events.now()==tick+1,"lost event");
        for (U32 j=0;j<count;++j)
            require(out[j]==Event{tick,2,j,1,j^0x98123},"order mismatch");
        auto storage=events.storage();
        require(!storage.slots,"empty slots retaining large buffers");
        peak=std::max(peak,storage.bytes());
        if (owned) {
            require(input.empty() && out.data()==start,"payload copied");
            input.swap(out);
        }
    }
    std::cout<<"deadline_burst events="<<count<<" lanes="<<lanes<<" owned="<<owned<<" warmup=1 first_ms="<<first
             <<" retained_payload_bytes="<<peak<<" spare="<<events.storage().spare
             <<" scratch="<<events.storage().sorting<<" batches="<<repeats+1<<'\n';
    queue.print("submit"); order.print("order_dispatch"); complete.print("total");
    std::cout<<"over_12.5_ms="<<std::count_if(complete.data.begin(),complete.data.end(),
        [](double value){return value>12.5;})<<'\n';
    memory();
    events.release_idle();
    require(!events.storage().bytes(),"failed to release idle storage");
    std::cout<<"released=1 result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
