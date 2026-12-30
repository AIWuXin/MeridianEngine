#include "streets.hpp"
#include <meridian/codec.hpp>
#include <meridian/executor.hpp>
#include <bit>
#include <iomanip>
#include <sstream>
#include <type_traits>

namespace {
using namespace lab;
using namespace lab::city;
constexpr U32 duration=6000,rush=540,close_at=380,reopen_at=710,save_at=512;
constexpr U32 street_close=593,street_open=850;
constexpr U32 targets=4;
constexpr U64 first=U64{1}<<42;
constexpr std::array profiles{RouteProfile{1,1},RouteProfile{2,2}};

// Each bank has several detailed street networks sharing a trunk.
// Two traffic directions, each with a scheduled fast crossing and a
// longer, unscheduled road. No requests or capacities are cloned at a
// boundary. All ids and priorities compete in one graph.
struct Scenario {
    U32 cities,each,width,lanes;
    bool disrupted,local_edit;
    Streets streets;
    std::vector<NodeId> layout;
    std::vector<Link> links;
    LinkId main;
    Timetable services;
    U32 rows() const {return cities*each;}
    U32 groups() const {return 1+(each-1)/width;}
    U32 places() const {return cities*targets;}
    NodeId local_nodes() const {return streets.graph().nodes();}
    NodeId west() const {return cities*local_nodes();}
    NodeId nodes() const {return west()+2;}
    U32 seats() const {return std::max(6u,rows()/700);}
    NodeId workplace(U32 district,U32 t) const {
        return local_nodes()*district+streets.work[(district*37+t*179+151)%streets.work.size()].node;
    }
    Scenario(const District& district,U32 count,U32 people,U32 batch,U32 threads,U32 shock):
        cities(count),each(people),width(batch),lanes(threads),disrupted(shock==1 || shock==2),
        local_edit(shock==1 || shock==3),streets(district.view) {
        const auto& map=streets.graph();
        auto pair=[&](NodeId a,NodeId b,Passage p){
            links.push_back({a,b,p});links.push_back({b,a,p});
        };
        for (U32 c=0;c<cities;++c) {
            layout.push_back(local_nodes());
            const auto start=c*local_nodes();
            for (auto e:map.links()) {
                e.from+=start;
                e.to+=start;
                links.push_back(e);
            }
            const auto station=west()+c%2;
            pair(start+map.links()[streets.bridge[0]].from,station,{26+c%5,32});
            pair(start+map.links()[streets.bridge[3]].from,station,{18+c%3,28});
        }
        layout.push_back(1);layout.push_back(1);
        main=static_cast<LinkId>(links.size());
        pair(west(),west()+1,{35,seats(),3});
        pair(west(),west()+1,{141,std::max(3u,rows()/2100),3});
        services.lines={{main,3,{0}},{main+1,3,{1}}};
    }
    template<class Solver>
    U32 input(Solver& sim,U32 now,U64& queued) const {
        if (disrupted && (now==close_at || now==reopen_at)) {
            for (U32 i=0;i<2;++i) {
                auto p=links[main+i].passage;
                if (now==close_at) {
                    queued+=sim.queue_size(main+i);
                    p.capacity=0;
                }
                sim.change(main+i,p);
            }
        }
        if (local_edit && (now==street_close || now==street_open)) {
            for (U32 i=0;i<2;++i) {
                auto b=streets.bridge[i];
                auto p=links[b].passage;
                if (now==street_close) p.capacity=0;
                sim.change(b,p);
            }
        }
        if (now>=rush) return 0;
        const auto range=periodic_slice(groups(),now,rush);
        U32 sent=0;
        for (U32 c=0;c<cities;++c) for (auto k=range.begin;k<range.end;++k) {
            const auto start=k*width;
            const auto count=std::min(width,each-start);
            const auto key=draw(1141,c,k,47);
            const auto home=streets.homes[key%streets.homes.size()].node;
            const auto dest=static_cast<U32>((key>>19)%(cities/2))*2+(1-c%2);
            const auto t=static_cast<U32>((key>>37)%targets);
            const auto profile=profiles[t%2];
            const auto rank=static_cast<U32>((key>>59)%5);
            Request r{first+c*each+start,c*local_nodes()+home,workplace(dest,t),
                      profile.access,rank,profile.units};
            if constexpr (std::is_same_v<Solver,RangeTransit>) {
                require(sim.submit(r,count),"range submission");
            } else {
                for (U32 j=0;j<count;++j,++r.id) require(sim.submit(r),"individual submission");
            }
            sent+=count;
        }
        return sent;
    }
    template<class Solver>
    double prepare(Solver& sim,Executor& pool,bool regions=true) const {
        Stopwatch watch;
        if (regions) {
            require(sim.prepare_regions(layout,profiles,{places()/2,128ull<<20},&pool),"region budget");
        }
        for (U32 c=0;c<cities;++c) for (U32 t=0;t<targets;++t)
            require(sim.route(west()+1-c%2,workplace(c,t),profiles[t%2]).reachable(),"unreachable door");
        return watch.ms();
    }
};
struct Sample {
    U32 moving,queued;
    std::array<U32,4> line;
    std::array<U64,4> load;
    bool operator==(const Sample&) const=default;
    template<class Solver>
    static Sample read(const Solver& sim,LinkId main) {
        auto c=sim.counts();
        require(!c.blocked && !c.pending,"unexpected backlog");
        Sample sample{static_cast<U32>(c.moving),static_cast<U32>(c.queued),{},{}};
        for (U32 i=0;i<4;++i) {
            sample.line[i]=static_cast<U32>(sim.queue_size(main+i));
            sample.load[i]=sim.queue_load(main+i);
        }
        return sample;
    }
};

// Preserve each admitted edge, individual wait and arrival, and all
// checkpoint bytes. Proof buffers are not part of the engine index.
struct Evidence {
    std::vector<Sample> steps;
    std::vector<ArrivalRun> arrivals;
    std::vector<AdmissionRun> admissions;
    std::size_t receipt{},entry{};
    U32 receipt_at{},entry_at{};
    std::string image;
    U64 saved{},runs{},readmit{};
    RegionStats before;
    double capture{},restore{},reheat{};

    template<class T,class Run>
    static void match(std::span<const T> actual,const std::vector<Run>& expected,
                      std::size_t& pos,U32& at,Tick now) {
        for (const auto& record:actual) {
            require(pos<expected.size(),"unexpected receipt");
            auto next=expected[pos].first;
            next.id+=at;
            require(next==record,"wrong receipt id, edge or time");
            if (++at==expected[pos].count) {
                ++pos;
                at=0;
            }
        }
        if (pos<expected.size()) {
            if constexpr (std::is_same_v<T,Arrival>)
                require(expected[pos].first.finish>now,"missing arrival");
            else require(expected[pos].first.entered>now,"missing admission");
        }
    }
    static std::string bytes(const TransitRuns& state) {
        std::ostringstream stream(std::ios::binary);
        ArchiveWriter out(stream,{1,0x7033,state.heads.now});
        write_transit_runs(out,1,state);
        out.finish();
        return std::move(stream).str();
    }
    void checkpoint(const Scenario& p,RangeTransit& solver,Executor& pool) {
        before=solver.network().region_stats();
        Stopwatch tick;
        auto frozen=solver.snapshot();
        saved=solver.counts().total();
        runs=frozen.lengths.size();
        image=bytes(frozen);
        capture=tick.ms();
        frozen={};
        tick={};
        std::istringstream stream(image,std::ios::binary);
        ArchiveReader reader(stream,{image.size(),2});
        auto recovered=read_transit_runs(reader,1,p.rows(),
            {p.nodes(),static_cast<U32>(p.links.size()),p.rows(),2});
        reader.finish();
        require(solver.restore(std::move(recovered)),"failed region restore");
        restore=tick.ms();
        require(bytes(solver.snapshot())==image,"changed traffic after reload");
        reheat=p.prepare(solver,pool);
    }
};

struct Totals {
    U64 sent{},arrived{},hops{},travel{},wait{},moving_time{},wait_time{},replanned{},entered{},mixed{};
    U64 last{},digest{};
    U32 peak{},line{},trunk{};
    std::array<U64,4> via{};
    bool operator==(const Totals&) const=default;
    void record(const Arrival& a,U32 count) {
        arrived+=count;
        last=std::max(last,a.finish);
        hops+=a.hops*count;
        wait+=a.waited*count;
        travel+=(a.finish-a.start)*count;
        for (U32 i=0;i<count;++i)
            digest=mix64(digest+draw(a.start,a.id+i,a.finish,(a.waited<<32)+a.hops));
    }
    void entry(const Scenario& p,U32 tick,const Admission& r,U32 count,std::array<U32,4>& origins,
               std::array<U64,4>& seats) {
        entered+=count;
        if (r.link<p.main) return;
        const auto i=r.link-p.main;
        require(i<4 && r.entered==tick,"invalid crossing");
        if (i<2) {
            require(tick%3==i && (!p.disrupted || tick<close_at || tick>=reopen_at),"closed service");
        }
        auto c=static_cast<U32>((r.id-first)/p.each);
        require((r.id+count-1-first)/p.each==c && (c%2)==i%2,"wrong origin bank");
        via[i]+=count;
        origins[i]|=1u<<c;
        seats[i]+=U64{r.units}*count;
        require(seats[i]<=p.links[r.link].passage.capacity,"overbooked trunk");
    }
    void observe(const Sample& s) {
        const auto active=s.moving+s.queued;
        require(arrived+active==sent,"lost passengers");
        peak=std::max(peak,active);
        line=std::max(line,s.queued);
        trunk=std::max(trunk,std::accumulate(s.line.begin(),s.line.end(),0u));
        moving_time+=s.moving;
        wait_time+=s.queued;
    }
    void verify(const Scenario& p) const {
        require(sent==p.rows() && sent==arrived && travel==moving_time+wait_time && wait==wait_time &&
            hops==entered && via[0]+via[2]==sent/2 && via[1]+via[3]==sent/2 && mixed && trunk && wait,
            "activity, wait or crossing mismatch");
        require(via[0] && via[1] && bool(via[2])==p.disrupted && bool(via[3])==p.disrupted &&
            bool(replanned)==p.disrupted,"ineffective closure");
    }
};
template<class Solver,bool regions>
Totals simulate(const Scenario& p,Evidence& test,Executor& pool) {
    constexpr bool packed=std::is_same_v<Solver,RangeTransit>;
    using Entry=std::conditional_t<packed,AdmissionRun,Admission>;
    Solver sim(p.nodes(),p.links,p.places());
    if constexpr (!packed) sim.reserve_capacity(p.rows());
    sim.set_timetable(p.services);
    test.receipt=test.entry=0;
    test.receipt_at=test.entry_at=0;
    const auto init=p.prepare(sim,pool,regions);
    const auto* label=packed?"regional":regions?"separate":"full";
    const auto stats=sim.network().region_stats();
    std::cout<<label<<" warm_ms="<<init;
    if constexpr (regions) {
        std::cout<<" regions="<<stats.regions<<" gates="<<stats.gates<<" crossings="<<stats.crossings
            <<" profiles="<<stats.profiles<<" destinations="<<stats.destinations
            <<" payload_bytes="<<stats.payload_bytes;
    } else {
        std::cout<<" tree_bytes="<<U64{sim.network().stats().builds}*p.nodes()*12;
    }
    std::cout<<std::endl;
    memory();
    Totals total;
    std::vector<Entry> admitted;
    Samples all,active;
    double backlog=0,worst=0;
    U32 over=0,late=0;
    for (U32 tick=0;tick<duration;++tick) {
        const bool live=sim.counts().total()!=0;
        Stopwatch watch;
        const auto posted=p.input(sim,tick,total.replanned);
        const auto arrivals=sim.step(UINT32_MAX,&admitted);
        const auto sample=Sample::read(sim,p.main);
        const auto ms=watch.ms();
        all.add(ms);
        if (live || posted) active.add(ms);
        over+=ms>12.5;
        backlog=std::max(0.,backlog+ms-12.5);
        late+=backlog>0;
        worst=std::max(worst,backlog);
        total.sent+=posted;
        std::array<U32,4> origins{};
        std::array<U64,4> seats{};
        if constexpr (packed) {
            test.steps.push_back(sample);
            test.admissions.insert(test.admissions.end(),admitted.begin(),admitted.end());
            test.arrivals.insert(test.arrivals.end(),arrivals.begin(),arrivals.end());
            for (const auto& r:admitted) total.entry(p,tick,r.first,r.count,origins,seats);
            for (const auto& a:arrivals) total.record(a.first,a.count);
            if (tick+1==save_at) test.checkpoint(p,sim,pool);
        } else {
            require(sample==test.steps[tick],"queue, load or traffic mismatch");
            test.match(std::span<const Admission>{admitted},test.admissions,test.entry,test.entry_at,tick);
            test.match(arrivals,test.arrivals,test.receipt,test.receipt_at,tick);
            for (const auto& r:admitted) total.entry(p,tick,r,1,origins,seats);
            for (const auto& a:arrivals) total.record(a,1);
            if (tick+1==save_at)
                require(Evidence::bytes(TransitRuns::compress(sim.snapshot()))==test.image,"archive mismatch");
        }
        for (auto bits:origins) total.mixed+=std::popcount(bits)>1;
        total.observe(sample);
    }
    require(!sim.counts().total() && sim.now()==duration,"route network did not drain");
    total.verify(p);
    all.print(std::string{label}+"_step");
    active.print(std::string{label}+"_active");
    std::cout<<label<<" over_12_5="<<over<<" late="<<late<<" peak_debt_ms="<<worst
        <<" close_ms="<<all.data[close_at]<<" reopen_ms="<<all.data[reopen_at]
        <<" local_close_ms="<<all.data[street_close]<<" local_open_ms="<<all.data[street_open]<<'\n';
    auto rt=sim.network().stats();
    if constexpr (packed) {
        const auto z=sim.network().region_stats();
        const auto b=test.before;
        require(!rt.builds && !z.evictions && !b.evictions &&
            z.queries+b.queries==z.hits+b.hits+z.builds+b.builds,"cold or missed region rows");
        std::cout<<"queries="<<z.queries+b.queries<<" hits="<<z.hits+b.hits
            <<" builds="<<z.builds+b.builds<<" evictions="<<z.evictions+b.evictions
            <<" gates_searched="<<z.gate_searches+b.gate_searches
            <<" region_rebuilds="<<z.region_rebuilds+b.region_rebuilds
            <<" target_rebuilds="<<z.target_rebuilds+b.target_rebuilds
            <<" proof_runs="<<test.admissions.size()<<'\n';
        std::cout<<"checkpoint="<<save_at<<" saved="<<test.saved<<" runs="<<test.runs
            <<" bytes="<<test.image.size()<<" capture_ms="<<test.capture<<" restore_ms="<<test.restore
            <<" reheat_ms="<<test.reheat<<std::endl;
    } else {
        require(!rt.evictions && !rt.shortcut_queries && test.entry==test.admissions.size() &&
            test.receipt==test.arrivals.size(),"route or receipt check incomplete");
        if constexpr (regions) {
            const auto z=sim.network().region_stats();
            require(!rt.builds && !z.evictions && z.queries==z.hits+z.builds,"separate routing");
            std::cout<<"separate_builds="<<z.builds<<" separate_hits="<<z.hits
                <<" separate_searches="<<z.gate_searches<<" separate_rebuilds="<<z.region_rebuilds<<std::endl;
        } else {
            std::cout<<"full_builds="<<rt.builds<<" full_hits="<<rt.hits
                <<" full_repairs="<<rt.repaired_trees<<" expanded="<<rt.expanded_nodes<<std::endl;
        }
    }
    memory();
    return total;
}

void run(U32 cities,U32 each,U32 width,U32 lanes,U32 closure) {
    require(cities%2==0 && width<=each/32,"use even cities, width <= residents per city / 32");
    District district;
    Scenario p(district,cities,each,width,lanes,closure);
    std::cout<<std::fixed<<std::setprecision(6)
        <<"cities="<<cities<<" each="<<each<<" rows="<<p.rows()<<" width="<<width
        <<" groups="<<cities*p.groups()<<" lanes="<<lanes<<" closure="<<closure
        <<" trunk_edit="<<p.disrupted<<" local_edit="<<p.local_edit
        <<" ticks="<<duration<<" nodes="<<p.nodes()<<" links="<<p.links.size()
        <<" targets="<<p.places()<<" seats="<<p.seats()<<" warmup=0"<<std::endl;
    Executor pool(lanes);
    Evidence evidence;
    auto result=simulate<RangeTransit,true>(p,evidence,pool);
    auto individual=simulate<Transit,true>(p,evidence,pool);
    require(result==individual,"different individual traffic totals");
    auto baseline=simulate<Transit,false>(p,evidence,pool);
    require(result==baseline,"different traffic totals");
    // Exact post-step samples from the validated replay. Keep even a
    // one-tick interruption visible in the offline inspection chart.
    auto history=[&](const char* name,auto get) {
        std::cout<<"trace_"<<name<<" ";
        for (U32 t=0;t<=result.last;++t) {
            if (t) std::cout<<',';
            std::cout<<get(evidence.steps[t],t);
        }
        std::cout<<'\n';
    };
    history("moving",[](const Sample& s,U32){return s.moving;});
    history("waiting",[](const Sample& s,U32){return s.queued;});
    history("fast",[](const Sample& s,U32){return s.line[0]+s.line[1];});
    history("bypass",[](const Sample& s,U32){return s.line[2]+s.line[3];});
    history("arrived",[&](const Sample& s,U32 t){
        const auto posted=t>=rush?p.groups():periodic_slice(p.groups(),t,rush).end;
        const auto sent=p.cities*std::min(posted*p.width,p.each);
        return sent-s.moving-s.queued;
    });
    std::cout<<"peak_active="<<result.peak<<" peak_queued="<<result.line<<" peak_trunk="<<result.trunk
        <<" main_east="<<result.via[0]<<" main_west="<<result.via[1]
        <<" bypass_east="<<result.via[2]<<" bypass_west="<<result.via[3]
        <<" mixed_departures="<<result.mixed<<" replanned="<<result.replanned<<'\n'
        <<"sent="<<result.sent<<" arrived="<<result.arrived<<" waited="<<result.wait
        <<" last="<<result.last<<" hops="<<result.hops<<" travel="<<result.travel
        <<" wait_integral="<<result.wait_time<<" moving_integral="<<result.moving_time
        <<" methods=3 matched_entries="<<result.entered<<" byte_equal="<<evidence.image.size()
        <<" digest="<<result.digest<<" result=PASS\n";
}
}
int main(int argc,char** argv) try {
    require(argc<=6,"usage: linked cities each width lanes closure");
    run(argc>1?number(argv[1],4,16):8,argc>2?number(argv[2],1024,16384):8192,
        argc>3?number(argv[3],1,128):16,argc>4?number(argv[4],1,16):4,
        argc>5?number(argv[5],0,3):1u);
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
