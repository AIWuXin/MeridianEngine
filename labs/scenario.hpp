#pragma once

#include "population.hpp"
#include "shipments.hpp"
#include "regional_fabric.hpp"
#include "workshops.hpp"
#include "settlements.hpp"
#include "town_lane.hpp"
#include "basins.hpp"
#include "capital.hpp"
#include <meridian/codec.hpp>
#include <fstream>
#include <memory>
#include <mutex>
#include <streambuf>

namespace lab {

// Composite stress fixture. The engine has no knowledge of this schema.
struct Scenario {
    static constexpr U32 schema = 2;
    static constexpr U64 content = 0x43524f5353303031ULL;
    static constexpr U32 with_jobs=0x100,with_local=0x200,with_basins=0x400,with_capital=0x800;
    static constexpr U32 with_plan=0x1000;
    BridgePlan plan;
    Population population;
    std::shared_ptr<const city::Capital> capital;
    std::unique_ptr<Workshops> workshops;
    std::unique_ptr<daily::Settlements> settlements;
    std::vector<Crossing> cities;
    std::vector<Shipments> freight;
    std::unique_ptr<regions::Fabric> districts;
    Calendar calendar;
    std::vector<Event> batch;
private:
    // Simulation state still has one writer. A capture request racing
    // a step must see a complete boundary. An unexpected worker exception
    // quarantines this instance until the host replaces it from a save.
    friend class RegisteredScenario;
    mutable std::mutex boundary_;
    bool complete_=true;
    std::unique_ptr<Executor> inline_region_;
public:
    void overlap_jobs(bool enable) {
        if (enable && !inline_region_) inline_region_=std::make_unique<Executor>(1);
        if (!enable) inline_region_.reset();
    }

    static DistrictBands residence(U32 rows,U32 count,bool weighted) {
        DistrictBands bands{rows,rows/1000,count,40,daily::solar_spread};
        return weighted?basin_bands(bands):bands;
    }
    bool weighted() const noexcept { return settlements && settlements->weighted(); }
    Tick horizon() const noexcept {
        return Tick{plan.days?plan.days:BridgePlan::legacy_days}*Crossing::cycle;
    }
    // Change the remaining closure policy, including days not yet in the
    // calendar. An already dispatched command is never retrospectively edited.
    void set_closures(U32 mask) {
        std::lock_guard guard(boundary_);
        require(complete_,"incomplete scenario");
        // Short or legacy files have no separate plan. Their last explicit
        // midnight (or the current day) fixes the remaining horizon.
        auto days=plan.days;
        if (!days) {
            auto last=calendar.now()?calendar.now()-1:Tick{0};
            for (const auto& e:calendar.snapshot()) last=std::max(last,e.tick);
            require(last<daily::legacy_until,"invalid legacy command horizon");
            days=static_cast<U32>(last/Crossing::cycle+1);
        }
        BridgePlan next{days,mask};
        next.reset(calendar,static_cast<U32>(cities.size()));
        plan=days>BridgePlan::window?next:BridgePlan{};
    }
    void initialize(U32 rows, U32 count, U32 days, Executor& pool, bool exchange=true, U32 regional=0,
                    U32 work_layout=0,bool local=false,bool basins=false,bool expanded=false) {
        require(days && days<=BridgePlan::max_days,"scenario horizon outside supported range");
        plan={days,BridgePlan::all(count)};
        require(!expanded || (count && regional && work_layout && exchange),"expanded city needs a region and jobs");
        if (expanded) capital=city::Capital::reference();
        require(!basins || local,"basins require local shifts");
        require(!local || (regional && exchange && rows%1000==0 && rows<=30'000'000),
            "local shifts require full regional groups");
        require(rows >= count * Crossing::roster, "detailed rows exceed global roster");
        population.initialize(rows, pool);
        if (exchange) {
            freight.reserve(count);
            for (U32 i=0;i<count;++i) freight.emplace_back(days>BridgePlan::legacy_days);
        }
        if (work_layout) {
            require(exchange,"workshops require freight");
            workshops=std::make_unique<Workshops>();
            workshops->initialize(work_layout,rows/4,count);
        }
        if (regional) {
            require(exchange && regional<=2 && (regional!=2 || rows==geo::count*1000),
                "invalid regional profile");
            const auto bands=residence(rows,count,basins);
            if (local) settlements=std::make_unique<daily::Settlements>(bands);
            districts=std::make_unique<regions::Fabric>(rows,count,true,regional==2,local,bands.offsets);
            districts->initialize(population);
        }
        for (U32 i = 0; i < count; ++i) {
            // The single-lane reference intentionally uses only the
            // independent hub solver. Both paths must produce one archive.
            if (!i && capital) cities.push_back(capital->create(pool.lanes()>1));
            else cities.emplace_back(42ULL + i);
        }
        plan.reset(calendar,count);
        // Short archives already store every future key. No unrecorded
        // horizon or policy may affect a subsequent decision on reload.
        if (days<=BridgePlan::window) plan={};
    }

    // Optional host measurements, indexed by city rather than worker.
    // Every timestamp is relative to the same steady-clock start.
    struct Trace {
        struct Lane { double enter{},routed{},settled{}; U64 work{}; };
        bool counters=false;
        bool profile=false;
        double commands{},start_roster{};
        regions::Fabric::Timing regional{};
        Stopwatch watch;
        double roster{},cities{},regions{},work{},local{};
        double region_start{},work_start{},work_end{},town_start{},town_end{};
        std::array<Lane,16> lane{};
    };
private:
    Tick begin_step(Executor& pool,Trace* trace,bool within_window=false) {
        if (!within_window) require(complete_,"incomplete scenario");
        if (trace) require(cities.size()<=trace->lane.size(),"too many diagnostic lanes");
        const auto tick = calendar.now();
        require(tick<horizon(),"end of scenario");
        // A window verifies both clocks before the fork and after the
        // join. The primary must not inspect a concurrently advancing town.
        if (!within_window) require(!settlements || settlements->now()==tick,"regional shift clock drift");
        if (tick && tick%Crossing::cycle==0)
            require(calendar.next_deadline()==tick,"no following city day");
        // Rejection leaves the calendar and every solver at the old tick.
        require(calendar.pop(batch,&pool), "duplicate command");
        complete_=false;
        plan.refill(calendar,static_cast<U32>(cities.size()));
        if (trace && trace->profile) trace->commands=trace->watch.ms();
        return tick;
    }
public:
    void step(Executor& pool,Trace* trace=nullptr,proof::StepLog* log=nullptr,TownLane* side=nullptr) {
        std::lock_guard guard(boundary_);
        require(!side || (settlements && !side->active()),"invalid town lane");
        const auto tick=begin_step(pool,trace);
        try {
            if (side) side->start(*settlements,log,trace?&trace->watch:nullptr);
            main_chain(tick,pool,trace,log);
            if (side) {
                const auto span=side->finish();
                if (trace) {
                    trace->town_start=span.begin;
                    trace->town_end=span.end;
                }
            } else if (settlements) {
                if (trace) trace->town_start=trace->work;
                settlements->step(pool,log?&log->wakes:nullptr,log && log->delay);
                if (trace) trace->town_end=trace->watch.ms();
            }
            if (trace) trace->local=trace->watch.ms();
            complete_=true;
        } catch (...) {
            if (side) side->drain();
            throw;
        }
    }
private:
    void roster_step(Tick tick,Executor& pool,Trace* trace) {
        if (trace && trace->profile) trace->start_roster=trace->watch.ms();
        population.step(tick, pool);
        if (trace) trace->roster=trace->watch.ms();
    }
    template<bool detached=false>
    void city_step(Tick tick,Executor& pool,Trace* trace,proof::StepLog* log,
                   std::span<const Event> input={}) {
        if constexpr (!detached) input=batch;
        const auto count = static_cast<U32>(cities.size());
        if (log) log->cities.resize(count);
        auto advance = [&](U32, Range r) {
            for (auto i = r.begin; i < r.end; ++i) {
                if (log && log->delay) proof::perturb(tick,i);
                if (trace) trace->lane[i].enter=trace->watch.ms();
                auto started=trace && trace->counters?ThreadWork::sample():0;
                auto& c = cities[i];
                for (const auto& e : input)
                    if (e.source == i) c.edit(e.payload != 0);
                const auto from=c.sent;
                const auto home=c.back?c.back->sent:0;
                auto* events=log?&log->cities[i]:nullptr;
                if (events) events->reset();
                auto arrivals=c.step(false,UINT32_MAX,nullptr,{},events);
                if (trace) trace->lane[i].routed=trace->watch.ms();
                if constexpr (!detached) {
                    if (districts && from!=c.sent)
                        districts->verify_departures(population,i,from,c.sent);
                    if (districts && c.back && home!=c.back->sent)
                        districts->verify_departures(population,i,home,c.back->sent);
                } else static_cast<void>(home);
                if (!freight.empty()) freight[i].step(c,from,arrivals,events);
                if (workshops) workshops->receive(i,arrivals);
                if (trace) {
                    auto& lane=trace->lane[i];
                    if (started) lane.work=ThreadWork::since(started);
                    lane.settled=trace->watch.ms();
                }
            }
        };
        // Do not wake a worker pool for empty per-city steps.
        if (tick % Crossing::cycle < 1000) pool.run(count,1,advance);
        else advance(0,{0,count});
        if (trace) trace->cities=trace->watch.ms();
    }
    void regional_step(Executor& partition,Trace* trace,proof::StepLog* log,Tick at=0) {
        if (trace) trace->region_start=trace->watch.ms();
        if (districts) districts->step(at?at:calendar.now(),partition,log,
            trace && trace->profile?&trace->regional:nullptr);
        if (trace) trace->regions=trace->watch.ms();
    }
    void workshop_step(Trace* trace,proof::StepLog* log,Tick at=0) {
        if (trace) trace->work_start=trace->watch.ms();
        if (workshops) workshops->step(at?at:calendar.now(),cities,nullptr,log?&log->work:nullptr);
        if (trace) trace->work_end=trace->watch.ms();
    }
    void main_chain(Tick tick,Executor& pool,Trace* trace,proof::StepLog* log) {
        roster_step(tick,pool,trace);
        city_step(tick,pool,trace,log);
        if (inline_region_ && districts && workshops && pool.lanes()>1) {
            pool.run(2,1,[&](U32 index,Range) {
                if (!index) regional_step(*inline_region_,trace,log);
                else workshop_step(trace,log);
            });
        } else {
            regional_step(pool,trace,log);
            workshop_step(trace,log);
        }
        if (trace) trace->work=trace->watch.ms();
    }
public:
    U64 audit(U32 days) const {
        std::lock_guard guard(boundary_);
        require(complete_,"incomplete scenario");
        require(calendar.now() == Tick{days} * Crossing::cycle && !calendar.size(), "calendar drift");
        U64 digest = population.audit(days);
        for (const auto& c : cities) {
            require(c.transport.now() == calendar.now() && c.delivered == Crossing::requests &&
                !c.transport.counts().total() && (c.back || (c.affected && c.in_flight_at_close)), "bad drain");
            digest = mix64(digest + c.digest + c.wait_total);
            if (c.back) {
                require(c.back->sent==Crossing::requests && c.back->arrived==Crossing::requests,
                    "missing workers at home");
                digest=mix64(digest+c.back->digest+c.back->wait+c.back->hops);
            }
        }
        for (auto& f:freight) digest=mix64(digest+f.audit());
        if (workshops) digest=mix64(digest+workshops->audit(calendar.now(),cities,freight));
        if (settlements) {
            require(settlements->now()==calendar.now(),"wrong shift audit time");
            digest=mix64(digest+settlements->audit());
        }
        return districts?districts->audit(population,digest):digest;
    }
    SaveInfo header() const {
        const auto variant=schema+(plan.days>BridgePlan::window?with_plan:0u)+
            (workshops?with_jobs:0u)+(settlements?with_local:0u)+
            (weighted()?with_basins:0u)+(capital?with_capital:0u);
        const auto signature=content^(capital?capital->roster:0);
        if (districts && districts->physical())
            return {variant+3,signature^districts->fingerprint(),calendar.now()};
        return {variant+(districts?2u:static_cast<U32>(!freight.empty())),signature,calendar.now()};
    }

    struct CityImage {
        Transit::Frozen transit;
        std::array<U64,12> stats;
        std::vector<U64> pairs;
        std::optional<Shipments::Frozen> freight;
        std::optional<city::Capital::ReturnImage> home;
        void capture(const Crossing& c) {
            c.transport.freeze_into(transit);
            stats={c.seed,c.digest,c.wait_total,c.hops,c.delivered,c.sent,c.last_tick,
                   c.longest,c.peak_queue,c.peak_pending,c.affected,c.in_flight_at_close};
            // Non-participating locals have immutable default timing fields.
            // Emit those on the save thread to keep the file layout stable.
            pairs.clear();
            pairs.reserve(Crossing::requests*2);
            for (const auto& v:std::span{c.local}.first(Crossing::requests)) {
                pairs.push_back(v.finish);
                pairs.push_back(v.wait);
            }
            if (c.back) {
                if (!home) home.emplace();
                home->capture(*c.back);
            } else home.reset();
        }
    };
    struct Frozen {
        SaveInfo header;
        BridgePlan plan{};
        Population::Rows rows;
        Population::Groups groups;
        std::vector<Event> events;
        std::vector<CityImage> cities;
        std::optional<regions::Fabric::Frozen> districts;
        std::optional<Workshops::Frozen> workshops;
        std::optional<daily::Settlements::Frozen> settlements;
        void save(ArchiveWriter& w) const {
            require(w.info()==header,"incorrect snapshot header");
            write_table(w,1,rows);
            write_table(w,2,groups);
            write_events(w,3,events);
            w.begin({4,1,4});
            w.integer<U32>(static_cast<U32>(cities.size()));
            w.end();
            U32 tag=5;
            if (header.schema&with_plan) {
                w.begin({tag++,1,8});
                w.integer(plan.days);
                w.integer(plan.mask);
                w.end();
            }
            for (const auto& c:cities) {
                write_transit(w,tag++,c.transit.snapshot());
                w.begin({tag++,1,c.stats.size()*8ULL+Crossing::roster*16ULL});
                w.array<U64>(c.stats);
                w.array<U64>(c.pairs);
                static constexpr auto empty=[] {
                    std::array<U64,2048> data{};
                    for (std::size_t i=0;i<data.size();i+=2) data[i]=UINT64_MAX;
                    return data;
                }();
                std::size_t left=(Crossing::roster-Crossing::requests)*2;
                while (left) {
                    const auto size=std::min(empty.size(),left);
                    w.array<U64>(std::span{empty}.first(size));
                    left-=size;
                }
                w.end();
                if (c.home) c.home->write(w,tag);
                if (c.freight) c.freight->write(w,tag);
            }
            if (districts) districts->write(w,tag);
            if (workshops) workshops->write(w,tag);
            if (settlements) settlements->write(w,tag);
        }
    };
    // Keep the city buffers between saves. Release shared world pages as
    // soon as the writer completes so subsequent edits do not keep copying.
    static void release_pages(Frozen& image) {
        for (auto& c:image.cities) if (c.freight) c.freight->state.clear();
        image.rows={};
        image.groups={};
        image.districts.reset();
        image.workshops.reset();
        if (image.settlements) image.settlements->records={};
    }
    // Diagnostic pass only. One owned slot per task. All offsets are
    // measured from the same instant on the thread requesting the save.
    struct CaptureTrace {
        struct Slot {double begin{},end{};};
        Stopwatch watch;
        std::vector<Slot> slots;
        double setup{},end{};
    };
    void capture(Frozen& next,Executor* pool=nullptr,CaptureTrace* trace=nullptr) const {
        std::lock_guard guard(boundary_);
        require(complete_,"incomplete scenario");
        next.header=header();
        next.plan=plan;
        next.events=calendar.snapshot();
        next.cities.resize(cities.size());
        const auto count=static_cast<U32>(cities.size());
        const auto tail=count*2+4;
        U32 tasks=tail;
        if (settlements) {
            if (!next.settlements) next.settlements.emplace();
            tasks+=settlements->prepare(*next.settlements);
        } else next.settlements.reset();
        if (trace) {
            trace->slots.resize(tasks);
            trace->setup=trace->watch.ms();
        }
        // Launch the largest page directories first. Keep small village
        // slices at the end so an idle lane can pick up the next range.
        auto copy=[&](U32,Range part) {
            for (U32 i=part.begin;i<part.end;++i) {
                if (trace) trace->slots[i].begin=trace->watch.ms();
                if (i>=tail) settlements->capture(*next.settlements,i-tail);
                else if (i==0) {
                    if (districts) next.districts.emplace(districts->freeze());
                    else next.districts.reset();
                } else if (i==1) {
                    if (workshops) next.workshops.emplace(workshops->freeze());
                    else next.workshops.reset();
                } else if (i<count+2) {
                    const auto id=i-2;
                    auto& orders=next.cities[id].freight;
                    if (freight.empty()) orders.reset();
                    else {
                        if (!orders) orders.emplace();
                        freight[id].capture(*orders);
                    }
                } else if (i<tail-2) next.cities[i-count-2].capture(cities[i-count-2]);
                else if (i==tail-2) next.rows=population.rows.snapshot();
                else next.groups=population.groups.snapshot();
                if (trace) trace->slots[i].end=trace->watch.ms();
            }
        };
        if (pool) pool->run(tasks,1,copy);
        else copy(0,{0,tasks});
        if (trace) trace->end=trace->watch.ms();
    }
    Frozen snapshot(Executor* pool=nullptr) const {
        Frozen next{};
        capture(next,pool);
        return next;
    }
    void save(ArchiveWriter& w) const { snapshot().save(w); }

    // This selection is local to the reader. Diagnostic replay restores
    // its reference using the general town solver and independent routes.
    enum class Reader { standard, reference };
    static std::unique_ptr<Scenario> load(ArchiveReader& r,Reader mode=Reader::standard) {
        auto next=read_records(r,60'000'000,mode);
        r.finish();
        return next;
    }
    // A larger host may append its own chunks. It must verify the archive
    // footer before publishing the returned state to any other thread.
    static std::unique_ptr<Scenario> read_records(ArchiveReader& r,U32 max_rows=60'000'000,
                                                  Reader mode=Reader::standard) {
        const bool rolling=(r.info().schema&with_plan)!=0;
        require(r.info().tick<=(rolling?BridgePlan::end_tick:daily::legacy_until),
                "scenario tick out of range");
        const bool with_work=(r.info().schema&with_jobs)!=0;
        const bool local=(r.info().schema&with_local)!=0;
        const bool basins=(r.info().schema&with_basins)!=0;
        const bool expanded=(r.info().schema&with_capital)!=0;
        const auto profile=r.info().schema&~(with_jobs|with_local|with_basins|with_capital|with_plan);
        const bool physical=profile==schema+3;
        const bool regional=physical || profile==schema+2;
        const bool exchange=regional || profile==schema+1;
        require((!local || regional) && (!basins || local),"unsupported local profile");
        require(!expanded || (regional && with_work),"unsupported expanded profile");
        auto capital_plan=expanded?city::Capital::reference():nullptr;
        const auto expected_content=content^(physical?geo::atlas()->signature:0)^(capital_plan?capital_plan->roster:0);
        require((exchange || (profile==schema && !with_work)) && r.info().content==expected_content,
                "unsupported scenario or geographical revision");
        auto result = std::make_unique<Scenario>();
        result->capital=std::move(capital_plan);
        auto& p = result->population;
        p.rows = Population::Rows::read(r,1,max_rows);
        p.groups = Population::Groups::read(r,2,max_rows/4);
        require(p.rows.size() == p.groups.size()*4 && p.rows.extent() == p.rows.size()
            && p.groups.extent() == p.groups.size(), "invalid pairing");
        p.validate(r.info().tick);
        auto events = read_events(r,3,rolling?2*16*BridgePlan::window:100'000u);
        require(result->calendar.restore(r.info().tick, events), "invalid calendar");
        require(r.expect(4).bytes == 4, "bad city count");
        const auto count = r.integer<U32>();
        r.end();
        require(count > 0 && count <= 16 && U64{count}*Crossing::roster <= p.rows.size(),
            "city count outside limits");
        U32 tag=5;
        if (rolling) {
            require(r.expect(tag++).bytes==8,"invalid bridge plan length");
            result->plan={r.integer<U32>(),r.integer<U32>()};
            r.end();
            require(result->plan.days>BridgePlan::window && result->plan.matches(result->calendar,count),
                    "invalid rolling schedule");
        }
        for (auto& e : events) require(e.source<count && e.payload<2 && !e.phase && !e.sequence &&
            e.tick<result->horizon() && e.tick%Crossing::cycle==
                (e.payload?Crossing::close_at:0), "bad command");
        const auto now=r.info().tick;
        const auto first=now?((now-1)/Crossing::cycle)*Crossing::cycle:0;
        const auto sent=std::min<Tick>(now-first,Crossing::rush)*(Crossing::requests/Crossing::rush);
        for (U32 i = 0; i < count; ++i) {
            const bool first_city=!i && result->capital;
            auto& c=first_city?result->cities.emplace_back(result->capital->create(mode==Reader::standard)):
                result->cities.emplace_back(42ULL+i);
            const auto& network=c.transport.network();
            auto state=read_transit(r,tag++,{network.nodes(),static_cast<U32>(network.links().size()),
                Crossing::requests,0});
            require(state.now==now && state.nodes==network.nodes() && state.timetable==Timetable{} &&
                state.links.size()==network.links().size(),"incompatible network");
            const auto phase=now-first;
            const bool returning=first_city && phase>Crossing::return_at;
            // Query the pristine, all-open network before applying the
            // saved bridge state. All fixture costs are physical time.
            // Only the expanded city assigns each quartet the same doors.
            const U32 stride=first_city?4u:1u;
            std::vector<Tick> walk(Crossing::requests/stride),back;
            if (first_city) back.resize(walk.size());
            for (U32 k=0;k<walk.size();++k) {
                auto& q=c.local[stride*k];
                walk[k]=c.transport.route(q.home,q.target).cost;
                if (first_city) back[k]=c.transport.route(q.target,q.home).cost;
            }
            if (!state.links[c.main()].passage.capacity) {
                require(phase>Crossing::close_at && (!first_city || phase<=Crossing::reopen_at),
                    "bridge closed outside schedule");
                c.switch_bridge(true);
            }
            require(std::equal(state.links.begin(),state.links.end(),network.links().begin()),
                "city topology changed");
            std::array<U64,12> stats{};
            require(r.expect(tag++).bytes == stats.size()*8ULL + Crossing::roster*16ULL,
                "invalid local data size");
            r.array<U64>(stats);
            require(stats[0]==42ULL+i && stats[5]==sent && stats[6]<=now &&
                stats[7]<Crossing::cycle,"wrong city profile");
            const auto person_ticks=now*Crossing::requests;
            require(stats[2]<=person_ticks && stats[3]<=person_ticks-stats[2] &&
                    stats[8]<=Crossing::requests && stats[9]<=Crossing::requests &&
                    stats[10]<=Crossing::requests &&
                    stats[11]<=(first/Crossing::cycle+(phase>Crossing::close_at))*Crossing::requests,
                    "city totals exceed elapsed time or population");
            for (const auto& j:state.journeys) {
                if (first_city) {
                    result->capital->check(j,c,first,phase);
                    continue;
                }
                const auto& q=j.request;
                require(q.id<sent && q.units==1 && q.access==UINT32_MAX && !q.priority,
                    "invalid local request");
                const auto& person=c.local.at(static_cast<std::size_t>(q.id));
                require(q.origin==person.home && q.destination==person.target &&
                    j.start==first+person.start,"journey does not match roster");
            }
            require(c.transport.restore(std::move(state)), "invalid transit");
            require(stats[4] <= stats[5] && stats[5] <= Crossing::requests &&
                stats[5]-stats[4] == (returning?0:c.transport.counts().total()), "bad pending count");
            c.digest = stats[1]; c.wait_total = stats[2]; c.hops = stats[3];
            c.delivered = static_cast<U32>(stats[4]); c.sent = static_cast<U32>(stats[5]);
            c.last_tick = static_cast<U32>(stats[6]); c.longest = static_cast<U32>(stats[7]);
            c.peak_queue = static_cast<std::size_t>(stats[8]);
            c.peak_pending = static_cast<std::size_t>(stats[9]);
            c.affected = static_cast<std::size_t>(stats[10]);
            c.in_flight_at_close = static_cast<std::size_t>(stats[11]);
            std::vector<U64> pairs(c.local.size()*2);
            r.array<U64>(pairs);
            Tick wait_sum=0,latest=0,longest=0;
            for (std::size_t j = 0; j < c.local.size(); ++j) {
                require(j<Crossing::requests || (pairs[2*j]==UINT64_MAX && !pairs[2*j+1]),
                    "non-participant has a journey");
                if (j<Crossing::requests) {
                    const auto finish=pairs[2*j],wait=pairs[2*j+1];
                    const bool complete=j<sent && (returning || !c.transport.find(j));
                    require(Crossing::receipt(finish,wait,first,phase,c.local[j].start,complete,
                        walk[j/stride]),"invalid delivery time");
                    if (finish!=UINT64_MAX) {
                        wait_sum+=wait;
                        latest=std::max(latest,finish);
                        longest=std::max(longest,finish%Crossing::cycle-c.local[j].start);
                    }
                }
                c.local[j].finish = pairs[2*j];
                c.local[j].wait = pairs[2*j+1];
            }
            r.end();
            require(c.last_tick==latest && c.wait_total>=wait_sum && c.longest>=longest &&
                    (first || (c.wait_total==wait_sum && c.longest==longest)),
                    "inconsistent commute counters");
            if (first_city) city::Capital::ReturnImage::read(r,tag,c,first,phase,back);
            if (exchange) result->freight.emplace_back(result->plan.days>BridgePlan::legacy_days).read(r,tag,c);
        }
        const auto bands=residence(p.rows.size(),count,basins);
        if (regional) {
            require(!physical || p.rows.size()==geo::count*1000,"wrong geographical roster");
            result->districts=std::make_unique<regions::Fabric>(p.rows.size(),count,true,physical,local,bands.offsets);
            result->districts->read(r,tag,p);
        }
        if (with_work) {
            result->workshops=std::make_unique<Workshops>();
            result->workshops->read(r,tag,p.groups.size(),result->cities,result->freight);
        }
        if (local) result->settlements=daily::Settlements::read(r,tag,bands,mode==Reader::standard);
        return result;
    }
};
} // namespace lab
