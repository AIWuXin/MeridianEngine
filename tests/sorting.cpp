#include "check.hpp"
#include <meridian/event_order.hpp>
#include <meridian/executor.hpp>
#include <algorithm>
#include <tuple>
#include <random>

using namespace meridian;
using U32=std::uint32_t;
void check(EventSorter& sorter,std::vector<Event> v,Executor& pool) {
    auto expected=v;
    auto less=[](auto& a,auto& b){
        return std::tie(a.tick,a.phase,a.source,a.sequence)<std::tie(b.tick,b.phase,b.source,b.sequence);
    };
    std::sort(expected.begin(),expected.end(),less);
    auto ok=std::adjacent_find(expected.begin(),expected.end(),
        [&](auto& a,auto& b){return !less(a,b);})==expected.end();
    CHECK(sorter.order(v,&pool)==ok);
    if (ok) CHECK(v==expected);
    else {
        auto full=[](const auto& a,const auto& b){
            return std::tie(a.tick,a.phase,a.source,a.sequence,a.payload)<
                   std::tie(b.tick,b.phase,b.source,b.sequence,b.payload);
        };
        std::sort(v.begin(),v.end(),full);
        std::sort(expected.begin(),expected.end(),full);
        CHECK(v==expected);
    }
}
int main() {
    EventSorter sorter;
    Executor pool(4);
    std::mt19937 rng(4321);
    for (U32 size:{0u,1u,2u,3u,16u,2047u,2048u,2049u,10337u,131073u,200000u}) {
        std::vector<Event> rows;
        rows.reserve(size);
        for (U32 i=0;i<size;++i) rows.push_back({0,0,i,0,i});
        check(sorter,rows,pool);
        if (size>10) {
            std::swap(rows[size/2],rows[size/2+1]);
            check(sorter,rows,pool);
            CHECK(sorter.stats().reordered==2);
            rows[size/2]={0,0,0,0,5};
            check(sorter,rows,pool);
            rows[size/2]={UINT64_MAX,0,0,0,5};
            check(sorter,rows,pool);
        }
        std::shuffle(rows.begin(),rows.end(),rng);
        check(sorter,rows,pool);
        for (U32 i=0;i<size;++i) {
            const auto x=draw(4,i,99,0);
            rows[i]={x,static_cast<U32>(rng()),static_cast<U32>(rng()),i,i^997};
        }
        check(sorter,rows,pool);
        if (size>1) {
            rows[0]=rows.back();
            rows[0].payload^=1;
            check(sorter,rows,pool);
        }
    }
    for (U32 variant=0;variant<9;++variant) {
        std::vector<Event> rows;
        for (U32 i=0;i<100003;++i) {
            auto k=draw(72,i,2,1);
            auto a=static_cast<U32>(k);
            auto b=static_cast<U32>(k>>32);
            Event e{0x8000'0000'0000'0000ULL+(k%6000),b%6,i/3,i%3,i};
            if (variant==1) e={std::uint64_t{b}<<27,a<<7,b,i,i};
            if (variant==2) e={7,b<<11,a%4,i,i};
            if (variant==3) e={8,0x7000u+(b%11),i,b%13,i};
            if (variant==4) e={k&1,(b%8)<<25,a%24000,i,i};
            if (variant==5) e={i==0?k:0,12345,a,i,i};
            if (variant==6) e={UINT64_MAX,4294967295u,31,a,i};
            if (variant==7) e={0,7,(a%8)<<23,(i<<4)|7u,i};
            if (variant==8) e={k%256,2,0,i<<8,i};
            rows.push_back(e);
        }
        std::shuffle(rows.begin(),rows.end(),rng);
        check(sorter,rows,pool);
        rows.front()=rows.back();
        rows.front().payload^=7;
        check(sorter,rows,pool);
    }
    for (unsigned field=0;field<4;++field) {
        std::vector<Event> rows;
        for (U32 i=0;i<72000;++i) {
            Event e{8,8,8,8,i};
            if (field==0) e.tick=UINT64_MAX-i;
            if (field==1) e.phase=UINT32_MAX-i;
            if (field==2) e.source=600000+i;
            if (field==3) e.sequence=i;
            rows.push_back(e);
        }
        std::shuffle(rows.begin(),rows.end(),rng);
        check(sorter,rows,pool);
        CHECK(sorter.stats().direct);
        rows[4000]=rows[100];
        check(sorter,rows,pool);
    }
    // Both tails, varying high/low bits inside the common prefix,
    // and duplicates at each level of the key. Outliers need not land
    // on any of the adaptive window's sample positions.
    for (U32 mode=0;mode<4;++mode) {
        constexpr U32 n=98513;
        std::vector<Event> rows(n);
        for (U32 i=0;i<n;++i) {
            auto x=draw(123,i,456,789);
            Event e{0x8000000000000000ULL,0x40000000u,0x20000000u,i,i};
            auto v=static_cast<U32>(x);
            if (mode==0) e.tick|=v%6000;
            if (mode==1) e.phase|=v%6000;
            if (mode==2) e.source|=v%6000;
            if (mode==3) e.sequence|=0x80000000u;
            if (i%251==0) {
                if (mode==0) e.tick=x;
                if (mode==1) e.phase=v;
                if (mode==2) e.source=v;
                if (mode==3) e.sequence=i;
            }
            if (i%353==0) e.tick=x;
            rows[i]=e;
        }
        std::shuffle(rows.begin(),rows.end(),rng);
        check(sorter,rows,pool);
        CHECK(sorter.stats().windowed);
        auto tail=std::max_element(rows.begin(),rows.end(),[](auto& a,auto& b){return a.tick<b.tick;});
        rows[tail==rows.begin()?1:0]=*tail;
        check(sorter,rows,pool);
    }
    // Repeated keys that balance the first histogram must still be caught
    // by the per-bucket marks. Cover high bits on both serial/parallel paths.
    Executor serial(1);
    for (auto* worker:{&serial,&pool}) for (U32 n:{65535u,65536u,65537u,131072u}) {
        std::vector<Event> v;
        v.reserve(n);
        for (U32 i=0;i<n;++i) v.push_back({UINT64_MAX-2*n+i,91,UINT32_MAX,4,i^7});
        std::reverse(v.begin(),v.end());
        check(sorter,v,*worker);
        CHECK(sorter.stats().direct);
        for (U32 id:{24u,1025u,n-50}) {
            auto copy=v;
            copy[23].tick=v[id].tick;
            check(sorter,copy,*worker);
            CHECK(sorter.stats().direct);
        }
        std::shuffle(v.begin(),v.end(),rng);
        for (U32 i=0;i<n;++i) {
            auto x=draw(0x1122,i,4,0);
            v[i]={i%257?0:x,4,static_cast<U32>(x),i,i+1};
        }
        std::shuffle(v.begin(),v.end(),rng);
        check(sorter,v,*worker);
        v.back()=v[17];
        v.back().payload++;
        check(sorter,v,*worker);
    }
    for (U32 trial=0;trial<400;++trial) {
        U32 n=15+static_cast<U32>(rng()%550);
        std::vector<Event> v;
        for(U32 i=0;i<n;++i) v.push_back({0,0,i,3,i+73});
        for (U32 i=0;i<trial%10;++i)
            v[rng()%n].source=static_cast<U32>(rng()%n);
        check(sorter,v,pool);
    }
}
