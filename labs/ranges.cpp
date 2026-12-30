#include "metrics.hpp"
#include <meridian/codec.hpp>
#include <meridian/executor.hpp>
#include <algorithm>
#include <array>
#include <sstream>
#include <type_traits>

namespace {
using namespace lab;
using namespace meridian;
using U16=std::uint16_t;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U32 ports=64,nodes=10,links=10,steps=6000,closed=112,reopen=311;
// The destination, access and seat requirement together key a route
// tree. One access class per port, two destinations, three seat counts.
constexpr U32 profiles_per_port=2*3;
constexpr U64 base=U64{1}<<41;

// A manifest is a consecutive id range, not an indivisible load. Each
// passenger needs 1..3 spaces. There are no inter-port links, so a second
// solver may also verify ports in parallel, with no shared decision cap.
struct Profile {
    U32 rows,width,spread,check,lanes;
    U32 each() const {return rows/ports;}
    U32 groups() const {return 1+(each()-1)/width;}
    U32 seats(U32 d) const {return std::max(4u,each()/(232u+d%7*11));}
    Passage ferry(U32 d,bool shut) const {return {15+d%5,shut?0u:seats(d),3};}
    U32 ramp(U32 d) const {return std::max(4u,each()/(1000u+d%5*20));}
    std::vector<Link> map(U32 first,U32 count) const {
        std::vector<Link> result;
        for (U32 k=0;k<count;++k) {
            const auto a=k*nodes,d=first+k;
            for (U32 i=0;i<4;++i) result.push_back({a+i,a+4,{4+5*i,UINT32_MAX}});
            result.push_back({a+4,a+7,ferry(d,false)});
            result.push_back({a+4,a+5,{16,ramp(d)}});
            result.push_back({a+5,a+6,{24,UINT32_MAX}});
            result.push_back({a+6,a+7,{18,UINT32_MAX}});
            result.push_back({a+7,a+8,{7,UINT32_MAX}});
            result.push_back({a+7,a+9,{12,UINT32_MAX}});
        }
        return result;
    }
    Timetable departures(U32 first,U32 count) const {
        Timetable t;
        for (U32 k=0;k<count;++k) t.lines.push_back({k*links+4,5,{0,2+(first+k)%3}});
        return t;
    }

    template<class Solver>
    U32 update(Solver& solver,U32 step,U32 first,U32 count,U64& replanned) const {
        if (step==closed || step==reopen) {
            for (U32 k=0;k<count;++k) {
                auto d=first+k;
                if (d%4) {
                    const auto edge=k*links+4;
                    if (step==closed) replanned+=solver.queue_size(edge);
                    solver.change(edge,ferry(d,step==closed));
                }
            }
        }
        if (step>=spread) return 0;
        const auto range=periodic_slice(groups(),step,spread);
        U32 sent=0;
        for (U32 k=0;k<count;++k) {
            auto d=first+k;
            for (U32 g=range.begin;g<range.end;++g) {
                const auto value=draw(42,d,g,79);
                const auto start=g*width;
                const auto n=std::min(width,each()-start);
                const U32 origin=k*nodes+g%4;
                const U32 target=k*nodes+8+static_cast<U32>(value&1);
                const U32 priority=static_cast<U32>((value>>3)%8);
                const U32 units=1+static_cast<U32>(((value>>8)%10)>=8)+static_cast<U32>(((value>>8)%10)==9);
                Request r{base+d*each()+start,origin,target,1u<<(d%2),priority,units};
                if constexpr (std::is_same_v<Solver,RangeTransit>) {
                    require(solver.submit(r,n),"range boarding failed");
                } else {
                    for (U32 i=0;i<n;++i,++r.id)
                        require(solver.submit(r),"individual boarding failed");
                }
                sent+=n;
            }
        }
        return sent;
    }
};

// A separate 8-byte-per-id audit array. Its allocation, full scan,
// checkpoint and per-id receipts are outside the solver timings.
struct Outcome {
    U16 start{},finish{},wait{},hops{};
    bool operator==(const Outcome&) const=default;
    U64 value() const {return (U64{start}<<48)|(U64{finish}<<32)|(U64{wait}<<16)|hops;}
};
static_assert(sizeof(Outcome)==8);

struct Record {
    U64 sent{},arrived{},travel{},wait{},hops{},time_integral{},wait_integral{};
    U64 replanned{};
    U64 peak{},line{},peak_runs{},decisions{},admissions{},splits{},trip_decisions{},trip_admissions{};
    U64 builds{},hits{},evictions{};
    U32 last{},active_ticks{};
    Samples tick,active;
    Record() {tick.data.reserve(steps); active.data.reserve(steps);}
    void add(const RangeTransit& s) {
        const auto r=s.stats();
        const auto trees=s.network().stats();
        builds+=trees.builds; hits+=trees.hits; evictions+=trees.evictions;
        decisions+=r.decisions; trip_decisions+=r.trips_decided;
        admissions+=r.admissions; trip_admissions+=r.trips_admitted; splits+=r.splits;
    }
    template<bool checking>
    void receipt(std::span<Outcome> rows,const Arrival& a,U32 n,U64 begin) {
        require(a.id>=begin && a.id-begin<rows.size() && n && n<=rows.size()-(a.id-begin) &&
            a.start<a.finish && a.finish<steps && a.waited<=a.finish-a.start &&
            (a.hops==3 || a.hops==5),"invalid arrival");
        const Outcome result{static_cast<U16>(a.start),static_cast<U16>(a.finish),
            static_cast<U16>(a.waited),static_cast<U16>(a.hops)};
        for (auto& saved:rows.subspan(static_cast<std::size_t>(a.id-begin),n)) {
            if constexpr (checking) {
                require(saved==result,"individual result diverged or repeated");
                saved.hops=0; // consumed exactly once by the independent solver
            }
            else {
                require(!saved.finish,"duplicate arrival");
                saved=result;
            }
        }
        arrived+=n;
        travel+=n*(a.finish-a.start);
        wait+=n*a.waited;
        hops+=n*a.hops;
        last=static_cast<U32>(a.finish);
    }
    void sample(Traffic t,double dt,bool busy) {
        require(!t.blocked && !t.pending && sent==arrived+t.total(),"passenger balance");
        peak=std::max<U64>(peak,t.total());
        line=std::max<U64>(line,t.queued);
        time_integral+=t.total();
        wait_integral+=t.queued;
        tick.add(dt);
        if (busy) {active.add(dt); ++active_ticks;}
    }
    void verify(U64 population) const {
        require(sent==population && sent==arrived && travel==time_integral &&
                wait==wait_integral && hops>=3*population && hops<=5*population &&
                last<steps && active_ticks,"invalid passenger audit");
    }
    void compare(const Record& other) const {
        require(other.sent==sent && other.arrived==arrived && other.travel==travel &&
            other.wait==wait && other.hops==hops && other.last==last &&
            other.replanned==replanned,"outcome balance changed");
    }
    void stats(const std::string& label) const {
        tick.print(label+"_all");
        active.print(label+"_busy");
        std::cout<<label<<" compute_ms="<<std::accumulate(tick.data.begin(),tick.data.end(),0.)
            <<" busy_steps="<<active_ticks<<" over_12.5_ms="
            <<std::count_if(tick.data.begin(),tick.data.end(),[](double ms){return ms>12.5;})
            <<" issue_ms="<<tick.data[0]<<" close_ms="<<tick.data[closed]
            <<" reopen_ms="<<tick.data[reopen]<<'\n';
    }
};

struct Capture {
    std::string image;
    U64 trips{},runs{};
    double take{},assemble{},encode{},decode{};
    static std::string canonical(const TransitRuns& state) {
        std::ostringstream data(std::ios::binary);
        ArchiveWriter out(data,{3,1882,state.heads.now});
        write_transit_runs(out,1,state);
        out.finish();
        return std::move(data).str();
    }
    void check(std::span<RangeTransit> model,Executor* pool=nullptr) {
        std::vector<TransitRuns> parts(model.size());
        auto together=[&](auto fn){
            auto each=[&](U32,Range slice){
                for (U32 i=slice.begin;i<slice.end;++i) fn(i);
            };
            if (pool) pool->run(ports,1,each);
            else each(0,{0,1});
        };
        auto capture=[&] {together([&](U32 i){parts[i]=model[i].snapshot();});};
        auto join=[&]{return pool?assemble_transit(parts):std::move(parts.front());};
        Stopwatch cost;
        capture();
        take=cost.ms();
        auto state=join();
        assemble=cost.ms()-take;
        for (const auto& s:model) trips+=s.counts().total();
        runs=state.lengths.size();
        image=canonical(state);
        encode=cost.ms()-take-assemble;
        state={}; parts.clear();
        std::istringstream stream(image,std::ios::binary);
        ArchiveReader in(stream,{image.size(),2});
        auto copy=read_transit_runs(in,1,static_cast<U32>(trips),
            {ports*nodes,ports*links,static_cast<U32>(runs)});
        in.finish();
        if (pool) {
            std::array<NetworkExtent,ports> layout{};
            layout.fill({nodes,links});
            parts=partition_transit(copy,layout);
        } else parts.push_back(std::move(copy));
        together([&](U32 i){require(model[i].restore(std::move(parts[i])),"restore rejected");});
        decode=cost.ms()-take-assemble-encode;
        capture();
        require(canonical(join())==image,"changed saved runs");
    }
};

template<class Solver>
Record simulate(Profile p,U32 first,U32 count,std::span<Outcome> outcomes,Capture* test,
                TransitRuns* evidence=nullptr) {
    Solver solver(nodes*count,p.map(first,count),profiles_per_port*count);
    solver.set_timetable(p.departures(first,count));
    constexpr bool grouped=std::is_same_v<Solver,RangeTransit>;
    const auto begin=base+first*p.each();
    Record r;
    for (U32 tick=0;tick<steps;++tick) {
        const auto live=solver.counts().total();
        Stopwatch step;
        const auto posted=p.update(solver,tick,first,count,r.replanned);
        auto receipts=solver.step();
        const auto elapsed=step.ms();
        r.sent+=posted;
        if constexpr (grouped) {
            r.peak_runs=std::max<U64>(r.peak_runs,solver.stats().runs);
            for (auto& range:receipts) r.receipt<false>(outcomes,range.first,range.count,begin);
        } else {
            for (auto& a:receipts) r.receipt<true>(outcomes,a,1,begin);
        }
        r.sample(solver.counts(),elapsed,live || posted);
        if (tick==199 && test) {
            if constexpr (grouped) {
                r.add(solver);
                test->check({&solver,1});
            } else {
                const auto packed=TransitRuns::compress(solver.snapshot());
                require(test->image==Capture::canonical(packed),"compressed baseline differs");
            }
        }
        if (tick==199 && evidence) {
            if constexpr (!grouped) *evidence=TransitRuns::compress(solver.snapshot());
        }
    }
    r.verify(outcomes.size());
    if constexpr (grouped) {
        r.add(solver);
        require(r.trip_decisions==r.hops+r.replanned && r.trip_admissions==r.hops &&
                r.decisions<=r.trip_decisions && r.admissions<=r.hops,"operation mismatch");
    }
    return r;
}

Record parallel(Profile p,std::span<Outcome> outcomes,Capture& test) {
    // Each port is a disconnected component. Advance all owners together,
    // then consume receipts in stable port/id order on the dispatcher.
    Executor pool(p.lanes);
    std::vector<RangeTransit> model;
    model.reserve(ports);
    for (U32 d=0;d<ports;++d) {
        model.emplace_back(nodes,p.map(d,1),profiles_per_port);
        model.back().set_timetable(p.departures(d,1));
    }
    struct alignas(64) Slice {
        U32 sent{},runs{};
        U64 replanned{};
        std::span<const ArrivalRun> receipts;
        Traffic traffic{};
    };
    std::array<Slice,ports> batch{};
    Record r;
    for (U32 tick=0;tick<steps;++tick) {
        const bool live=r.sent!=r.arrived;
        Stopwatch step;
        auto update=[&](U32,Range range){
            for (U32 d=range.begin;d<range.end;++d) {
                auto& part=batch[d];
                auto& s=model[d];
                part.sent=p.update(s,tick,d,1,part.replanned);
                part.receipts=s.step();
                part.traffic=s.counts();
                part.runs=static_cast<U32>(s.stats().runs); // <= trips in this port
            }
        };
        if (live || tick<p.spread || tick==closed || tick==reopen) pool.run(ports,1,update);
        else update(0,{0,ports});
        U32 posted=0;
        U64 active=0;
        Traffic after;
        for (auto& part:batch) {
            posted+=part.sent;
            active+=part.runs;
            auto& t=part.traffic;
            after.pending+=t.pending;
            after.blocked+=t.blocked;
            after.moving+=t.moving;
            after.queued+=t.queued;
        }
        const auto elapsed=step.ms();
        r.sent+=posted;
        r.peak_runs=std::max(r.peak_runs,active);
        for (const auto& part:batch)
            for (const auto& a:part.receipts) r.receipt<false>(outcomes,a.first,a.count,base);
        r.sample(after,elapsed,live || posted);
        if (tick==199) {
            for (auto& s:model) r.add(s);
            test.check(model,&pool);
        }
    }
    for (auto& part:batch) r.replanned+=part.replanned;
    for (auto& s:model) {
        require(s.now()==steps && !s.counts().total(),"port did not drain");
        r.add(s);
    }
    r.verify(outcomes.size());
    require(r.trip_decisions==r.hops+r.replanned && r.trip_admissions==r.hops &&
            r.decisions<=r.trip_decisions && r.admissions<=r.hops,"partition operation mismatch");
    return r;
}

void run(Profile p) {
    require(p.rows%ports==0 && p.width<=p.each() && (p.check!=1 || p.rows<=1'000'000),
        "use a multiple of 64, a width no larger than one port, and mode 2 above one million");
    std::cout<<std::fixed<<std::setprecision(6)<<"passengers="<<p.rows<<" ports="<<ports
        <<" width="<<p.width<<" requests="<<ports*p.groups()<<" spread="<<p.spread
        <<" proof="<<p.check<<" lanes="<<p.lanes<<" closures=48 ticks="<<steps<<" outcomes_bytes="<<p.rows*sizeof(Outcome)
        <<" warmup=0"<<std::endl;
    std::vector<Outcome> rows(p.rows);
    Capture checkpoint;
    auto packed=p.lanes?parallel(p,rows,checkpoint):simulate<RangeTransit>(p,0,ports,rows,&checkpoint);
    require(!packed.evictions && packed.builds<=ports*profiles_per_port*2 &&
        packed.hits+packed.builds==packed.decisions,"route cache accounting");
    packed.stats("range");
    std::cout<<"trees_per_port="<<profiles_per_port<<" builds="<<packed.builds
             <<" hits="<<packed.hits<<" evictions="<<packed.evictions<<'\n';
    std::cout<<"peak_active="<<packed.peak<<" peak_queued="<<packed.line
        <<" peak_runs="<<packed.peak_runs<<" decisions="<<packed.decisions
        <<" admissions="<<packed.admissions<<" splits="<<packed.splits
        <<" trip_decisions="<<packed.trip_decisions<<" replanned="<<packed.replanned<<'\n'
        <<"saved_at=200 trips="<<checkpoint.trips<<" runs="<<checkpoint.runs
        <<" bytes="<<checkpoint.image.size()<<" take_ms="<<checkpoint.take
        <<" assemble_ms="<<checkpoint.assemble<<" encode_ms="<<checkpoint.encode
        <<" decode_ms="<<checkpoint.decode<<" roundtrip=1\n"<<std::flush;
    memory();
    U64 digest=0;
    for (U32 i=0;i<p.rows;++i) {
        require(rows[i].finish,"unassigned passenger");
        digest=mix64(digest+draw(355,base+i,rows[i].value(),1));
    }
    if (p.check==1) {
        const auto plain=simulate<Transit>(p,0,ports,rows,&checkpoint);
        packed.compare(plain);
        require(packed.peak==plain.peak && packed.line==plain.line &&
            packed.active_ticks==plain.active_ticks,"changed active counts");
        plain.stats("individual");
        std::cout<<"proof_lanes=1 compared="<<plain.arrived<<" byte_equal="<<checkpoint.image.size()<<'\n';
    } else if (p.check==2) {
        // Same graph components, same absolute service times and per-port
        // ids. No link, priority decision, unit limit or receipt crosses
        // the partitions. Bounded validation working set for 30M trips.
        std::array<Record,ports> proofs;
        std::array<TransitRuns,ports> evidence;
        Executor pool(4);
        Stopwatch check;
        pool.run(ports,1,[&](U32,Range slice) {
            for (U32 d=slice.begin;d<slice.end;++d) {
                const auto area=std::span{rows}.subspan(d*p.each(),p.each());
                proofs[d]=simulate<Transit>(p,d,1,area,nullptr,&evidence[d]);
            }
        });
        require(Capture::canonical(assemble_transit(evidence))==checkpoint.image,
            "individual port checkpoints diverged");
        const auto elapsed=check.ms();
        Record totals;
        for (const auto& d:proofs) {
            totals.sent+=d.sent; totals.arrived+=d.arrived;
            totals.travel+=d.travel; totals.wait+=d.wait; totals.hops+=d.hops;
            totals.replanned+=d.replanned;
            totals.last=std::max(totals.last,d.last);
        }
        packed.compare(totals);
        std::cout<<"proof_lanes=4 independent_ports="<<ports<<" compared="<<totals.arrived
            <<" byte_equal="<<checkpoint.image.size()<<" check_wall_ms="<<elapsed<<'\n';
    }
    memory();
    if (p.check) for (auto& row:rows) require(!row.hops,"unverified individual receipt");
    std::cout<<"dispatched="<<packed.sent<<" arrived="<<packed.arrived<<" last="<<packed.last
        <<" hops="<<packed.hops<<" travel="<<packed.travel<<" time_integral="<<packed.time_integral
        <<" waited="<<packed.wait<<" wait_integral="<<packed.wait_integral
        <<" digest="<<digest<<" result=PASS\n";
}
} // namespace

int main(int argc,char** argv) try {
    require(argc<=6,"usage: ranges passengers width spread proof lanes");
    run({argc>1?number(argv[1],1024,30'000'000):320'000u,
         argc>2?number(argv[2],1,500'000):64u,
         argc>3?number(argv[3],1,1200):600u,
         argc>4?number(argv[4],0,2):1u,
         argc>5?number(argv[5],0,16):0u});
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
