// Repeat an actual late window under two worker counts. A slow wall-clock
// measurement is not an input. Preserve the original tick numbers, including
// the long prefix, so we can test whether the same work is slow again.
#include "comparison.hpp"
#include <array>
#include <set>
#include <string>

namespace {
using namespace lab;
struct Scratch {
    fs::path dir=fs::current_path()/("meridian-revisit-"+std::to_string(
        Clock::now().time_since_epoch().count()));
    fs::path start=dir/"start.bin",finish=dir/"end.bin";
    Scratch() { require(fs::create_directory(dir),"revisit directory in use"); }
    ~Scratch() {
        std::error_code ignored;
        fs::remove(start,ignored);
        fs::remove(finish,ignored);
        fs::remove(dir,ignored);
    }
};

std::unique_ptr<Scenario> reload(const fs::path& file,ArchiveId expected) {
    ArchiveInput input(file);
    ArchiveReader reader(input,{4ULL<<30,256});
    auto w=Scenario::load(reader);
    require(expected==reader.identity() && w->header()==expected.info,"wrong checkpoint");
    return w;
}

// This is an exact, small set of integer observations, not a substitute
// for comparing the complete canonical state at both ends of the window.
struct Activity {
    daily::Totals local;
    daily::Load active;
    U64 transfers;
    std::array<U64,4> cities;
    explicit Activity(const Scenario& w)
        :local(w.settlements->totals()),active(w.settlements->active()),
         transfers(w.districts->active()),cities{} {
        for (auto& c:w.cities) {
            const auto counts=c.transport.counts();
            cities[0]+=counts.pending;
            cities[1]+=counts.queued;
            cities[2]+=counts.moving;
            cities[3]+=counts.blocked;
        }
    }
    bool operator==(const Activity&) const=default;
};
struct Elapsed {
    double ms{},roster{},cities{},regional{},jobs{},local{};
    U64 counter{};
    void advance(Scenario& w,Executor& pool) {
        Scenario::Trace trace;
        trace.counters=true;
        const auto before=ThreadWork::sample();
        w.step(pool,&trace);
        counter=ThreadWork::since(before);
        ms=trace.watch.ms();
        roster=trace.roster;
        cities=trace.cities-roster;
        regional=trace.regions-trace.cities;
        jobs=trace.work-trace.regions;
        local=trace.local-trace.work;
    }
    void print(Tick tick,const Activity& a) const {
        std::cout<<" tick="<<tick<<" elapsed_ms="<<ms<<" roster="<<roster
                 <<" cities="<<cities<<" regional="<<regional<<" work="<<jobs
                 <<" settlement="<<local<<" main_work="<<counter
                 <<" rural_queued="<<a.active.queued<<" rural_moving="<<a.active.moving
                 <<" regional_active="<<a.transfers<<" urban_queued="<<a.cities[1]
                 <<" urban_moving="<<a.cities[2]<<'\n';
    }
};

struct Trial {
    Samples ticks;
    std::vector<Activity> counts;
    U64 digest{};
    void measure(Scenario& w,Executor& pool,U32 round,Tick start,Tick end,
                 const std::set<Tick>& watch,const Trial* reference) {
        const auto n=static_cast<std::size_t>(end-start);
        require(w.calendar.now()==start && start<end,"wrong resume time");
        ticks.data.reserve(n);
        if (!reference) counts.reserve(n);
        // visited() counts host-side wake-ups since the last load. A
        // restored timeline does not retain that diagnostic counter.
        const auto base_visits=w.settlements->visited();
        double worst=-1,backlog=0,peak=0;
        Tick slow=0,over=0,late=0,again=0,target_over=0;
        Elapsed slow_sample;
        auto next=watch.begin();
        for (Tick t=start;t<end;++t) {
            Elapsed time;
            time.advance(w,pool);
            const auto i=static_cast<std::size_t>(t-start);
            const Activity state(w);
            if (reference) {
                if (reference->counts[i]!=state) {
                    std::cerr<<"first divergent traffic sample at "<<t<<'\n';
                    throw std::runtime_error("replay changed activity");
                }
            } else counts.push_back(state);
            ticks.add(time.ms);
            if (time.ms>worst) {
                worst=time.ms;
                slow=t;
                slow_sample=time;
            }
            if (time.ms>12.5) {
                ++over;
                if (reference && reference->ticks.data[i]>12.5) ++again;
            }
            backlog=std::max(0.,backlog+time.ms-12.5);
            peak=std::max(peak,backlog);
            if (backlog>0) ++late;
            if (next!=watch.end() && t==*next) {
                std::cout<<"probe="<<round;
                time.print(t,state);
                if (time.ms>12.5) ++target_over;
                ++next;
            }
        }
        require(next==watch.end() && w.calendar.now()==end,"incomplete interval");
        std::cout<<"worst="<<round;
        slow_sample.print(slow,(reference?reference->counts:counts)[static_cast<std::size_t>(slow-start)]);
        ticks.print("window_"+std::to_string(round));
        digest=w.audit(static_cast<U32>(end/Population::period));
        require(!reference || digest==reference->digest,"different annual audit");
        std::cout<<"trial="<<round<<" lanes="<<pool.lanes()<<" compared_steps="<<(reference?n:0)
                 <<" over="<<over<<" overlap_with_first="<<again<<" probe_over="<<target_over
                 <<" late="<<late<<" peak_ms="<<peak<<" final_ms="<<backlog
                 <<" wakeups="<<w.settlements->visited()-base_visits<<" digest="<<digest<<'\n';
        std::cout.flush();
    }
};
} // namespace

int main(int argc,char** argv) try {
    using namespace lab;
    require(argc>=8 && argc<=71,
        "usage: meridian_revisit rows layout(0-2) days prefix_days lanes alternate_lanes tick [tick ...]");
    const auto rows=number(argv[1],500'000,30'000'000),layout=number(argv[2],0,2);
    const auto days=number(argv[3],2,360),cut=number(argv[4],1,days-1);
    const auto lanes=number(argv[5],1,32),other=number(argv[6],1,32);
    require(rows%1000==0 && lanes!=other,"invalid rows or worker comparison");
    const U32 start=cut*Population::period,end=days*Population::period;
    std::set<Tick> watch;
    for (int i=7;i<argc;++i)
        require(watch.emplace(number(argv[i],start,end-1)).second,"repeated target");
    std::cout<<std::fixed<<std::setprecision(6)<<"revisit seed="<<Population::seed
             <<" rows="<<rows<<" layout="<<layout<<" days="<<days<<" prefix="<<cut
             <<" start="<<start<<" end="<<end<<" lanes="<<lanes<<" alternate="<<other
             <<" probes="<<watch.size()<<" counter="<<ThreadWork::unit<<std::endl;
    Scratch scratch;
    Executor pool(lanes);
    auto w=std::make_unique<Scenario>();
    w->initialize(rows,4,days,pool,true,rows==30'000'000?2:1,1,true,layout>=1,layout==2);
    // Use the same early save/load as the annual combined profile.
    Samples prefix;
    prefix.data.reserve(start);
    for (U32 t=0;t<start;++t) {
        if (t==110) {
            const auto early=save(*w,scratch.start);
            w.reset();
            w=reload(scratch.start,early);
            require(fs::remove(scratch.start),"early checkpoint still in use");
        }
        Elapsed time;
        time.advance(*w,pool);
        prefix.add(time.ms);
        if ((t+1)%(30*Population::period)==0) {
            std::cout<<"through_day="<<(t+1)/Population::period<<'\n';
            std::cout.flush();
        }
    }
    prefix.print("prefix");
    const auto base=save(*w,scratch.start);
    std::cout<<"checkpoint="<<base.info.tick<<" bytes="<<fs::file_size(scratch.start)
             <<" checksum="<<base.checksum<<std::endl;
    Trial original;
    original.measure(*w,pool,0,start,end,watch,nullptr);
    const auto last=save(*w,scratch.finish);
    w.reset();
    for (U32 i=1;i<=2;++i) {
        Executor fresh(i==1?lanes:other);
        w=reload(scratch.start,base);
        std::cout<<"match_start="<<i;
        compare(*w,scratch.start);
        std::cout<<'\n';
        Trial repeat;
        repeat.measure(*w,fresh,i,start,end,watch,&original);
        std::cout<<"match_end="<<i;
        compare(*w,scratch.finish);
        std::cout<<'\n';
        w.reset();
    }
    std::cout<<"trials=3 compared_steps="<<2*(end-start)<<" final_bytes="<<fs::file_size(scratch.finish)
             <<" checksum="<<last.checksum<<" digest="<<original.digest<<" result=PASS\n";
} catch (const std::exception& ex) {
    std::cerr<<ex.what()<<'\n';
    return 1;
}
