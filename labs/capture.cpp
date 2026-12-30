#include "scenario.hpp"

namespace {
using namespace lab;

struct Cost {
    Samples create, release;
    template<class F,class G>
    void measure(F make,G inspect) {
        Stopwatch timer;
        double captured=0;
        {
            auto snapshot=make();
            captured=timer.ms();
            inspect(snapshot);
        }
        const auto total=timer.ms();
        create.add(captured);
        release.add(total-captured);
    }
    void print(const char* name) const {
        create.print(name);
        release.print(std::string(name)+"_inspect_release");
    }
};

// Measure the write cost a fast barrier could otherwise conceal. Keep one
// image alive for the next 90 steps, or drop its page references immediately
// as a control. Both variants do the same initial canonical materialization.
void resume(Scenario& world,Executor& pool,bool pinned) {
    const auto at=world.calendar.now();
    auto image=world.snapshot(&pool);
    U64 tickets=0,pages=0;
    std::vector<LedgerState> before;
    for (const auto& c:image.cities) {
        const auto& s=c.freight->state;
        tickets+=s.outstanding();
        pages+=s.pages();
        before.emplace_back(s.snapshot());
    }
    if (!pinned) Scenario::release_pages(image);
    Samples writes;
    writes.data.reserve(90);
    for (U32 i=0;i<90;++i) {
        Stopwatch next;
        world.step(pool);
        writes.add(next.ms());
    }
    U64 verified=0;
    for (U32 i=0;i<image.cities.size();++i) {
        const auto& old=image.cities[i].freight->state;
        if (pinned) {
            require(before[i]==old.snapshot(),"frozen tickets changed during resume");
            verified+=old.outstanding();
        } else require(!old.pages() && !old.outstanding(),"retained retired ticket pages");
    }
    require(pages && tickets && verified==(pinned?tickets:0),"invalid capture comparison");
    std::cout<<"resume_from="<<at<<" until="<<world.calendar.now()<<" pinned="<<pinned
             <<" live_tickets="<<tickets<<" retained_pages="<<(pinned?pages:0)
             <<" verified="<<verified<<" first_write_ms="<<writes.data.front()
             <<" over_budget="<<std::count_if(writes.data.begin(),writes.data.end(),
                 [](double t){return t>12.5;})<<'\n';
    writes.print("resume_"+std::to_string(at));
    memory();
}

// One separate instrumented snapshot after the distributions. Summed
// intervals can overlap. "tail" identifies the last component to finish.
void trace_tasks(const Scenario& world,Executor& pool) {
    Scenario::Frozen image{};
    Scenario::CaptureTrace trace;
    world.capture(image,&pool,&trace);
    const auto cities=static_cast<U32>(world.cities.size());
    const auto tail=4+cities*2;
    struct Group {double total{},longest{},last{};};
    std::array<Group,7> summary{};
    for (U32 i=0;i<trace.slots.size();++i) {
        const auto t=trace.slots[i];
        const auto group=i<2?i:i<2+cities?2u:i<tail-2?3u:i<tail?i+6-tail:6u;
        auto& g=summary[group];
        g.total+=t.end-t.begin;
        g.longest=std::max(g.longest,t.end-t.begin);
        g.last=std::max(g.last,t.end);
    }
    constexpr std::array labels{"regions","jobs","orders","cities","roster","accounts","towns"};
    std::cout<<"capture_trace_ms="<<trace.end<<" setup_ms="<<trace.setup;
    for (U32 i=0;i<summary.size();++i) {
        const auto& g=summary[i];
        std::cout<<' '<<labels[i]<<"_sum_ms="<<g.total<<' '<<labels[i]<<"_longest_ms="<<g.longest
                 <<' '<<labels[i]<<"_tail_ms="<<g.last;
    }
    std::cout<<'\n';
}

void benchmark(Scenario& world,Executor& pool,U32 at,U32 loops) {
    while (world.calendar.now()<at) world.step(pool);
    auto& p=world.population;
    auto& region=*world.districts;
    Cost rows, groups, areas, city, freight, transit, combined, reuse, jobs, villages;
    Scenario::Frozen recycled{};
    U64 used=0;
    for (U32 i=0;i<loops;++i) {
        combined.measure([&]{return world.snapshot(&pool);},[&](auto& image) {
            used+=image.header.tick+image.rows.size()+image.cities.front().pairs.size();
        });
        Stopwatch sample;
        world.capture(recycled,&pool);
        const auto capture_ms=sample.ms();
        used+=recycled.header.tick;
        Scenario::release_pages(recycled);
        if (i) {
            reuse.create.add(capture_ms);
            reuse.release.add(sample.ms()-capture_ms);
        }
        rows.measure([&]{return p.rows.snapshot();},[&](auto& data){used+=data.extent();});
        groups.measure([&]{return p.groups.snapshot();},[&](auto& data){used+=data.extent();});
        areas.measure([&]{return region.freeze();},[&](auto& data){used+=data.clock.now;});
        if (world.workshops) jobs.measure([&]{return world.workshops->freeze();},
            [&](auto& data){used+=data.counts[0];});
        if (world.settlements) villages.measure([&]{return world.settlements->freeze();},
            [&](auto& data){used+=data.agents;});
        city.measure([&]{
            Scenario::CityImage capture;
            capture.capture(world.cities.front());
            return capture;
        },[&](auto& data){used+=data.pairs.size();});
        transit.measure([&]{return world.cities.front().transport.freeze();},[](auto&){});
        freight.measure([&]{return world.freight.front().snapshot();},[&](auto& data){used+=data.totals[0];});
    }
    std::cout<<"tick="<<at<<" loops="<<loops<<" first_combined_ms="<<combined.create.data.front()
             <<" local_journeys="<<world.cities.front().transport.counts().total()
             <<" reader="<<used<<'\n';
    combined.print("combined");
    reuse.print("reused_after_first");
    rows.print("rows");
    groups.print("accounts");
    areas.print("regions");
    jobs.print("jobs");
    villages.print("towns");
    city.print("one_city_including_transit");
    transit.print("one_transit");
    freight.print("one_ledger");
    trace_tasks(world,pool);
    memory();
}
}
int main(int argc,char** argv) try {
    auto rows=argc>1?number(argv[1],600'000,30'000'000):1'200'000;
    auto loops=argc>2?number(argv[2],1,1000):15;
    auto lanes=argc>3?number(argv[3],1,16):4;
    const auto profile=argc>4?number(argv[4],0,4):0u;
    const bool pinned=argc<=5 || number(argv[5],0,1)!=0;
    const auto regional=rows==30'000'000 && profile?2u:1u;
    std::cout<<"capture rows="<<rows<<" cities=4 lanes="<<lanes<<" seed="<<Population::seed
             <<" profile="<<profile<<" regions="<<regional<<" warmup=0\n";
    Executor pool(lanes);
    Scenario world;
    world.initialize(rows,4,1,pool,true,regional,profile?1u:0u,profile>=2,profile>=3,profile==4);
    for (auto t:{110u,200u,6000u}) {
        benchmark(world,pool,t,loops);
        if (t<6000) resume(world,pool,pinned);
    }
    std::cout<<"digest="<<world.audit(1)<<" result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
