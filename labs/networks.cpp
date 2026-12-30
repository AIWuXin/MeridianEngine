#include "street_day.hpp"
#include "street_tables.hpp"
#include <iomanip>
#include <set>

namespace {
using namespace lab;
using namespace lab::city;

// Independent districts sharing one numbered street layout. Congestion,
// residents, capacities and clocks are never stored in the routing tables.
struct Sample {
    StreetTotals leg;
    U32 moving,waiting;
    std::array<U32,4> lines;
    bool operator==(const Sample&) const=default;
    static Sample read(const StreetDay& day) {
        const auto k=(day.now()-1)/StreetDay::return_at;
        auto load=day.transit.counts();
        Sample s{day.stats[k],static_cast<U32>(load.moving),static_cast<U32>(load.queued),{}};
        for (U32 i=0;i<4;++i) s.lines[i]=static_cast<U32>(day.transit.queue_size(day.roads.bridge[i]));
        return s;
    }
};

struct Market {
    U32 start;
    U64 seed;
    StreetDay day;
    std::vector<Sample> trace;
    Market(const Streets& map,U32 id,U32 rows,U32 start_at,const StreetTables& tables,bool proof)
        :start(start_at),seed(id?mix64(StreetDay::seed+id):StreetDay::seed),
         day(map,rows,(id%5)!=4,2,seed),trace(proof?StreetDay::duration:0) {
        tables.apply(day.transit);
        const auto counts=day.transit.network().stats();
        require(counts.active_tables==1 && counts.direction_tables==2 &&
            !counts.hub_bytes,"wrong street table binding");
    }
    void advance(U32 now) {
        if (now<start || now-start>=StreetDay::duration) return;
        require(day.now()==now-start,"skipped district tick");
        day.step();
        if (!trace.empty()) trace[now-start]=Sample::read(day);
    }
    U64 verify() const {
        // Construct a second world that has no direction tables and a
        // completely independent next-hop algorithm. Compare every step
        // in local time, then every personal result and final save byte.
        StreetDay other(day.roads,day.residents,day.disruption,1,seed);
        require(other.people==day.people && other.roster==day.roster,"different commuter assignments");
        for (auto& expected:trace) {
            other.step();
            require(Sample::read(other)==expected,"a district queue diverged");
        }
        auto archive=day.save();
        require(other.complete() && other.results==day.results && other.digest()==day.digest() &&
            archive==other.save(),"different complete commute or archive");
        return archive.size();
    }
};

void run(U32 count,U32 people,U32 lanes,U32 span,bool proof) {
    constexpr U32 length=StreetDay::duration;
    const U32 duration=length+(count-1)*span/count;
    std::cout<<std::fixed<<std::setprecision(6)<<"networks="<<count<<" each="<<people
        <<" lanes="<<lanes<<" spread="<<span<<" proof="<<proof<<" days=1 ticks="<<duration
        <<" rows="<<U64{count}*people<<" shared_layouts=1 width_profiles="<<std::min(count,2u)
        <<" warmup=0"<<std::endl;
    Executor pool(lanes);
    Stopwatch startup;
    District layout;
    Streets narrow(layout.view,Streets::Width::narrow),wide(layout.view,Streets::Width::regular);
    StreetTables directions(narrow,pool,true);
    directions.report();
    std::vector<Market> cities;
    cities.reserve(count);
    std::set<U64> assignments;
    U32 closures=0;
    for (U32 i=0;i<count;++i) {
        auto& c=cities.emplace_back(i%2?wide:narrow,i,people,i*span/count,directions,proof);
        require(assignments.insert(c.day.roster).second,"identical rosters");
        closures+=c.day.disruption;
    }
    std::cout<<"layout="<<layout.places.digest<<" streets_digest="<<narrow.digest<<" wide_digest="<<wide.digest
        <<" independent_rosters="<<assignments.size()<<" closures="<<closures
        <<" local_nodes="<<narrow.graph().nodes()<<" local_links="<<narrow.graph().links().size()
        <<" initialize_ms="<<startup.ms()<<std::endl;
    memory();
    Samples all,active;
    all.data.reserve(duration);active.data.reserve(duration);
    U64 peak=0,queued=0,wait_integral=0,time_integral=0;
    U32 over=0,late=0,peak_tick=0;
    double backlog=0,high=0;
    Stopwatch wall;
    for (U32 t=0;t<duration;++t) {
        Stopwatch step;
        pool.run(count,1,[&](U32,Range r) {
            for (auto i=r.begin;i<r.end;++i) cities[i].advance(t);
        });
        U64 moving=0,waiting=0;
        for (const auto& c:cities) {
            auto load=c.day.transit.counts();
            moving+=load.moving;
            waiting+=load.queued;
        }
        const auto elapsed=step.ms();
        if (moving+waiting>peak) {peak=moving+waiting;peak_tick=t;}
        queued=std::max(queued,waiting);
        wait_integral+=waiting;
        time_integral+=moving+waiting;
        all.add(elapsed);
        if (waiting+moving) active.add(elapsed);
        over+=elapsed>12.5;
        backlog=std::max(0.,backlog+elapsed-12.5);
        high=std::max(high,backlog);
        late+=backlog>0.;
    }
    const auto loop=wall.ms();
    all.print("all_networks");
    active.print("active_networks");
    std::cout<<"loop_ms="<<loop<<" peak_active="<<peak<<" peak_queued="<<queued
        <<" peak_tick="<<peak_tick<<" over_12.5_ms="<<over<<" late_completions="<<late
        <<" peak_synthetic_backlog_ms="<<high<<" final_synthetic_backlog_ms="<<backlog<<'\n';
    memory();
    U64 visits=0,returns=0,hops=0,elapsed=0,wait=0,calls=0,roster=0,digest=0;
    for (U32 i=0;i<count;++i) {
        auto& c=cities[i];
        auto& day=c.day;
        auto stats=day.transit.network().stats();
        require(day.complete() && !day.transit.counts().total() &&
            !stats.shortcut_queries && !stats.builds && stats.active_tables==1,"missing route coverage");
        const auto& out=day.stats[0];
        const auto& back=day.stats[1];
        visits+=out.arrived;
        returns+=back.arrived;
        wait+=out.waits+back.waits;
        hops+=out.hops+back.hops;
        elapsed+=out.elapsed+back.elapsed;
        calls+=stats.direction_queries;
        roster=mix64(roster^day.roster^i);
        const auto key=day.digest();
        digest=mix64(digest^key^i);
        std::cout<<"network="<<i<<" begin="<<c.start<<" closed="<<day.disruption
            <<" roster="<<day.roster<<" finished="<<day.now()<<" arrival_count="<<out.arrived+back.arrived
            <<" last_return="<<back.last<<" waits="<<out.waits+back.waits
            <<" travel="<<out.elapsed+back.elapsed<<" hops="<<out.hops+back.hops
            <<" north="<<out.via_north<<" table_hits="<<stats.direction_queries<<" state="<<key<<'\n';
    }
    require(visits==U64{people}*count && returns==visits && wait==wait_integral &&
        time_integral==elapsed && calls>=hops,"network integral mismatch");
    U64 bytes=0;
    if (proof) {
        Stopwatch audit;
        std::vector<U64> sizes(count);
        pool.run(count,1,[&](U32,Range r) {
            for (auto i=r.begin;i<r.end;++i) sizes[i]=cities[i].verify();
        });
        bytes=std::accumulate(sizes.begin(),sizes.end(),U64{0});
        std::cout<<"independent_ticks="<<length*count<<" outcomes="<<visits+returns
            <<" byte_equal="<<bytes<<" proof_ms="<<audit.ms()<<'\n';
    }
    std::cout<<"at_work="<<visits<<" at_home="<<returns<<" hops_total="<<hops
        <<" time_integral="<<time_integral<<" queue_integral="<<wait_integral<<" table_queries="<<calls
        <<" assignments="<<roster<<" digest="<<digest<<" result=PASS\n";
}
}

int main(int argc,char** argv) try {
    const auto count=argc>1?number(argv[1],1,32):10u;
    const auto people=argc>2?number(argv[2],100,100'000):100'000u;
    const auto lanes=argc>3?number(argv[3],1,32):4u;
    const auto spread=argc>4?number(argv[4],0,StreetDay::duration):0u;
    const bool proof=argc>5 && number(argv[5],0,1);
    require(argc<=6,"usage: networks cities riders lanes spread proof");
    run(count,people,lanes,spread,proof);
} catch (const std::exception& e) {
    std::cerr<<"networks: "<<e.what()<<'\n';
    return 1;
}
