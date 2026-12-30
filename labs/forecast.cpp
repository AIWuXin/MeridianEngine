#include "pulse.hpp"
#include "metrics.hpp"
#include <meridian/deadline.hpp>
#include <meridian/scheduled.hpp>
#include <array>
#include <future>
#include <memory>

namespace {
using namespace lab;
using namespace lab::pulse;
using namespace meridian;
constexpr U32 period=6000;

struct Totals {
    U64 events{},unused{},digest{},amount{};
    bool operator==(const Totals&) const=default;
};
struct Pending {
    std::vector<Meters> state;
    std::vector<Totals> totals;
    double rebuild_ms{},compute_ms{};
};

void settle(Meters& state,Tick end,Totals& totals,U32 offset) {
    const auto n=state.size();
    const auto day=end/period-1;
    auto hits=state.advance(end);
    std::vector<MeterEdit> edits;
    edits.reserve(hits.size());
    for (auto h:hits) {
        Pulse p(h.id+offset,n,period,2);
        auto expected=p.sample(0,day%2==1);
        require(h.rate==expected.rate && h.target==expected.target && h.unused==p.unused,
                "different pulse");
        edits.push_back({h.id,{h.target,h.target,0},p.sample(0,day%2==0)});
        totals.unused+=h.unused;
        const auto stamp=draw(667,h.id+offset,end,h.target);
        totals.amount+=stamp;
        totals.digest=mix64(totals.digest+stamp);
    }
    totals.events+=hits.size();
    require(state.apply(edits),"failed pulse reversal");
}
void edit(Meters& m,U32 id) {
    require(m.apply(std::array{MeterEdit{id,m.at(id),{1,1,0}}}),"missing conflict");
}
Meters initial(U32 n,U32 offset) {
    std::vector<Meter> data(n);
    for (U32 i=0;i<n;++i) data[i]=Pulse(i+offset,n,period,2).sample(0,false);
    return Meters(data);
}
}
int main(int argc,char** argv) try {
    const auto n=argc>1?number(argv[1],2,4'000'000):100'000u;
    const auto rounds=argc>2?number(argv[2],1,20):2u;
    const auto lead=argc>3?number(argv[3],2,150):20u;
    const auto conflicts=argc>4?number(argv[4],0,1024):0u;
    const auto parts=argc>5?number(argv[5],1,std::min(1024u,n/2)):1u;
    require(conflicts<=parts,"more edits than partitions");
    std::cout<<"synchronized="<<n<<" cycles="<<rounds<<" lead="<<lead
             <<" interval_ms=12.5 conflicts_last="<<conflicts<<" partitions="<<parts<<std::endl;
    auto first=[=](U32 i){return static_cast<U32>(U64{n}*i/parts);};
    std::vector<Meters> world;
    for (U32 i=0;i<parts;++i) world.push_back(initial(first(i+1)-first(i),first(i)));
    std::vector<Totals> totals(parts);
    std::vector<U32> failed;
    failed.reserve(parts);
    DeadlineWait wait;
    Samples stalls;
    U64 checked=0,digest=0;
    for (U32 cycle=1;cycle<=rounds;++cycle) {
        const auto end=Tick{cycle}*period;
        const auto start=end-lead;
        const auto changes=cycle==rounds?conflicts:0u;
        for (auto& m:world) require(m.next()==end && m.advance(start).empty(),"missing checkpoint");
        failed.clear();
        const auto launch=Clock::now();
        std::vector<Meters::Frozen> snap;
        snap.reserve(parts);
        for (const auto& m:world) snap.push_back(m.freeze());
        ScheduledTask<Pending> forecast(start,end,
            [frozen=std::move(snap),totals,end,parts,first](WorkPermit& permit) {
                Stopwatch build;
                Pending p;
                p.totals=totals;
                p.state.reserve(parts);
                for (const auto& cut:frozen) p.state.push_back(cut.branch());
                p.rebuild_ms=build.ms();
                Stopwatch compute;
                for (U32 i=0;i<parts && !permit.cancelled();++i)
                    settle(p.state[i],end,p.totals[i],first(i));
                p.compute_ms=compute.ms();
                return p;
            });
        const auto dispatch=std::chrono::duration<double,std::milli>(Clock::now()-launch).count();
        Tick observed=0;
        for (Tick j=1;j<lead;++j) {
            wait.until(launch+std::chrono::microseconds(12'500*j));
            require(!forecast.advance(start+j),"early result");
            for (auto& m:world) require(m.advance(start+j).empty(),"early threshold");
            if (j==lead/2) for (U32 i=0;i<changes;++i) edit(world[i],0);
            if (!observed && forecast.ready()) observed=j;
        }
        const auto due=launch+std::chrono::microseconds(12'500*lead);
        wait.until(due);
        Stopwatch handover;
        auto prediction=forecast.advance(end);
        require(bool(prediction),"missing result");
        // The configured rows have no cross-partition reads or writes.
        // Keep all outputs private until all affected parts are settled.
        for (U32 i=0;i<parts;++i) {
            auto ok=world[i].commit(prediction->state[i],end);
            require(ok==(i>=changes),"stale prediction policy");
            if (ok) totals[i]=prediction->totals[i];
            else failed.push_back(i);
        }
        const auto swap=handover.ms();
        U32 rerun=0;
        for (auto i:failed) {
            settle(world[i],end,totals[i],first(i));
            rerun+=world[i].size();
        }
        const auto rebuild=prediction->rebuild_ms,compute=prediction->compute_ms;
        const auto work=handover.ms();
        // Keep one detached version alive until a worker explicitly drops
        // it. Do not let destruction of a future's stored callable perform
        // this much work on the writer thread.
        auto reclaim=std::async(std::launch::async,
            [old=std::make_unique<Pending>(std::move(*prediction))]() mutable {
                Stopwatch timer;
                old.reset();
                return timer.ms();
            });
        prediction.reset();
        const auto ms=handover.ms();
        const auto finish=std::chrono::duration<double,std::milli>(Clock::now()-due).count();
        stalls.add(ms);
        std::cout<<"cycle="<<cycle<<" dispatch_ms="<<dispatch
                 <<" rebuild_ms="<<rebuild<<" compute_ms="<<compute
                 <<" first_seen="<<observed<<" accepted="<<parts-failed.size()
                 <<" rerun_rows="<<rerun<<" join_and_commit_ms="<<swap<<" with_fallback_ms="<<work<<" total_writer_ms="<<ms
                 <<" finish_after_planned_ms="<<finish;
        wait.until(due+std::chrono::microseconds(12'500));
        const bool reclaimed=reclaim.wait_for(std::chrono::seconds(0))==std::future_status::ready;
        std::cout<<" retired_by_next_step="<<reclaimed<<" worker_reclaim_ms="<<reclaim.get()<<std::endl;
        // Outside the measured handoff, reconstruct the global id stream
        // in canonical order, irrespective of partition size or rejection.
        U32 cursor=0;
        for (U32 i=0;i<parts;++i) {
            if (i<changes) ++cursor;
            for (auto h:world[i].hits()) {
                require(first(i)+h.id==cursor,"missing or duplicate meter hit");
                digest=mix64(digest+draw(667,cursor++,end,h.target));
                ++checked;
            }
        }
        require(cursor==n,"incomplete hit list");
    }
    // An ordinary, unpartitioned writer sees exactly the same edits.
    auto oracle=initial(n,0);
    Totals ref;
    for (U32 cycle=1;cycle<=rounds;++cycle) {
        const auto end=Tick{cycle}*period;
        if (conflicts && cycle==rounds) {
            require(oracle.advance(end-lead+lead/2).empty(),"unexpected hit");
            for (U32 i=0;i<conflicts;++i) edit(oracle,first(i));
        }
        settle(oracle,end,ref,0);
    }
    U64 events=0,unused=0,amount=0;
    for (U32 i=0;i<parts;++i) {
        events+=totals[i].events;
        unused+=totals[i].unused;
        amount+=totals[i].amount;
        for (U32 j=0;j<world[i].size();++j) {
            const auto id=first(i)+j;
            require(world[i].at(j)==oracle.at(id) && world[i].due(j)==oracle.due(id),"value mismatch");
        }
    }
    require(ref.events==events && checked==events && ref.unused==unused &&
            ref.digest==digest && ref.amount==amount,"event mismatch");
    stalls.print("handover_including_reclamation_submit");
    memory();
    std::cout<<"events="<<events<<" unused="<<unused<<" digest="<<digest
             <<" verified_rows="<<n<<" result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
