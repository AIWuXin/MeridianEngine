#include "metrics.hpp"
#include <meridian/event_order.hpp>
#include <meridian/executor.hpp>
#include <array>
#include <tuple>

namespace {
using namespace meridian;
using namespace lab;
using U32=std::uint32_t;
bool less(const Event& a,const Event& b) {
    return std::tie(a.tick,a.phase,a.source,a.sequence)<std::tie(b.tick,b.phase,b.source,b.sequence);
}
void bench(U32 n,U32 cases,U32 rounds,Executor& pool) {
    static const std::array names{"ordered","local","burst","mixed","wide","skew","sparse"};
    std::vector<Event> example;
    example.reserve(n);
    for (U32 i=0;i<n;++i) {
        const auto x=draw(3029,i,3,0);
        if (cases==5)
            example.push_back({(i%257==0?x:1000),2,static_cast<U32>(x),i,i^997});
        else if (cases==6)
            example.push_back({1000,2,static_cast<U32>(x%30'000'000),i,i^997});
        else if (cases==4) example.push_back({x,static_cast<U32>(x>>32),static_cast<U32>(x),i,i^997});
        else if (cases==3) example.push_back({x%6000,static_cast<U32>((x>>16)%6),i/3,i%3,i^997});
        else example.push_back({1000,2,i,0,i^997});
    }
    const auto first=cases==1?n/2:0;
    const auto last=cases==1?first+n/100:n;
    if (cases) for (auto i=last;i>first+1;--i) {
        auto j=static_cast<U32>(draw(3029,i,4,0)%(i-first));
        std::swap(example[i-1],example[first+j]);
    }
    auto expected=example;
    auto clone=example;
    std::sort(expected.begin(),expected.end(),less);
    Samples baseline,newpath;
    EventSorter sort;
    for (U32 pass=0;pass<rounds+1;++pass) {
        clone=example;
        Stopwatch old;
        if (!std::is_sorted(clone.begin(),clone.end(),less))
            std::sort(clone.begin(),clone.end(),less);
        auto dup=std::adjacent_find(clone.begin(),clone.end(),[](auto& a,auto& b){
            return !less(a,b);
        });
        const auto prior=old.ms();
        require(dup==clone.end() && clone==expected,"comparison result");
        clone=example;
        Stopwatch next;
        require(sort.order(clone,&pool),"unexpected duplicate");
        const auto elapsed=next.ms();
        require(clone==expected,"event sort mismatch");
        if (pass) { baseline.add(prior); newpath.add(elapsed); }
    }
    auto stats=sort.stats();
    std::cout<<"events="<<n<<" mode="<<names[cases]<<" lanes="<<pool.lanes()
             <<" sorted_span="<<stats.reordered<<" radix_passes="<<stats.passes
             <<" direct="<<stats.direct<<" partitioned="<<stats.partitioned<<" windowed="<<stats.windowed<<" blocks="<<stats.blocks<<" scratch_bytes="<<stats.scratch_bytes<<'\n';
    baseline.print("compare");
    newpath.print("adaptive");
}
}
int main(int argc,char** argv) try {
    const auto n=argc>1?number(argv[1],100,5'000'000):100'000;
    const auto lanes=argc>2?number(argv[2],1,16):4;
    const auto count=argc>3?number(argv[3],1,100):9;
    Executor pool(lanes);
    std::cout<<"event_batch seed=3029 warmup=1\n";
    const auto first=argc>4?number(argv[4],0,6):0;
    const auto last=argc>5?number(argv[5],first,6):6;
    for (U32 i=first;i<=last;++i) bench(n,i,count,pool);
    std::cout<<"result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
