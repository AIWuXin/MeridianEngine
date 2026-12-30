#include "check.hpp"
#include "../labs/world_io.hpp"
#include <sstream>

namespace {
using namespace lab;
using namespace lab::daily;

const DistrictBands layout{1000,1,0,4,solar_spread};

std::string bytes(const Settlements::Frozen& f) {
    std::ostringstream sink(std::ios::binary);
    ArchiveWriter out(sink,{4,52,f.tick});
    f.write(out,1);
    out.finish();
    return sink.str();
}
std::unique_ptr<Settlements> read(const std::string& data) {
    std::istringstream source(data,std::ios::binary);
    ArchiveReader in(source);
    auto s=Settlements::read(in,1,layout);
    in.finish();
    return s;
}
void counters() {
    static_assert(shift_count>=192'000 && sizeof(Records::value_type)==8);
    static_assert(Tick{half}*shift_count==576'000'000);
    for (U32 count:{1u,719u,720u,721u,1023u,1024u,1025u,65'535u,65'536u,191'999u,192'000u}) {
        for (U32 changes:{0u,count/2,count}) {
            const Memory m{count,limit-1,2,changes,count*half+limit-1};
            const auto word=m.bits();
            const auto v=Memory::from(word);
            CHECK(v.count==count && v.wait==m.wait && v.line==m.line &&
                  v.changes==changes && v.arrival==m.arrival && v.bits()==word);
            if (count<1024) CHECK(word==(count|(U64{m.wait}<<10)|(U64{m.line}<<20)|
                                         (U64{changes}<<22)|(U64{m.arrival}<<32)));
        }
    }
    THROWS_AS(std::runtime_error,(Memory{shift_count+1,0,0,0,576'000'100}.bits()));
    THROWS_AS(std::runtime_error,(Memory{1024,0,0,1025,1024*half}.bits()));
    THROWS_AS(std::runtime_error,(Memory{1024,1024,0,0,1024*half}.bits()));
    THROWS_AS(std::runtime_error,(Memory{1024,0,3,0,1024*half}.bits()));
    THROWS_AS(std::runtime_error,(Memory{1024,0,1,0,1024*half+limit}.bits()));
}
void continuous() {
    Settlements run(layout);
    Executor one(1),many(4);
    const auto at=run.towns()[0].place;
    const auto last=Tick{513}*Population::period;
    std::unique_ptr<Settlements> resumed;
    bool seen1023=false,seen1024=false;
    U32 saves=0;
    while (run.now()<last) {
        run.step(one);
        if (resumed) {
            resumed->step(many);
            CHECK(resumed->totals()==run.totals() && resumed->active()==run.active());
            CHECK(resumed->records(0)==run.records(0));
        }
        const auto t=run.now();
        const auto first=Memory::from(run.records(0).front());
        const bool before=!seen1023 && first.count==1023;
        const bool after=!seen1024 && first.count==1024;
        seen1023|=before;
        seen1024|=after;
        if (before || after || t==Tick{360}*Population::period || t==Tick{361}*Population::period ||
            t==at.begins(1023)+close_at+1 || t==last) {
            const auto data=bytes(run.freeze());
            if (resumed) CHECK(bytes(resumed->freeze())==data);
            resumed=read(data);
            resumed->wake_wheel(true);
            resumed->reuse_networks(true);
            resumed->two_queues(true);
            resumed->plan_method(saves%2?PlanMethod::attributes:PlanMethod::departures);
            CHECK(bytes(resumed->freeze())==data);
            ++saves;
        }
    }
    CHECK(seen1023 && seen1024 && run.audit()==resumed->audit());
    CHECK(run.finish_open_waves().arrived==run.agents()*1026);
    std::cout<<"continuous_days=513 steps="<<run.now()<<" agents="<<run.agents()
             <<" shift_1023=1 shift_1024=1 restores="<<saves<<" digest="<<run.audit()<<'\n';
}

// Build an actual reachable prefix for one town. Visit every decision,
// gate change, release and arrival. Only proven idle intervals are omitted.
// The destination fixture starts at the final local wave, not tick zero.
void last_wave() {
    Settlements empty(layout);
    auto f=empty.freeze();
    const auto at=empty.towns()[0].place;
    const auto until=at.begins(shift_count-1);
    const auto end=Tick{half}*shift_count;
    Tick actions=0;
    {
        Town town(at);
        auto writer=f.records.prepare(0);
        Tick t=at.phase;
        while (t<until) {
            const auto delta=town.step(writer,t,false);
            f.totals+=delta.delta;
            ++actions;
            CHECK(delta.next>t && delta.next<=until);
            t=delta.next;
        }
        CHECK(!town.flow && f.totals.sent==f.totals.arrived &&
              f.totals.arrived==(shift_count-1)*f.agents);
    }
    f.tick=until;
    const auto original=bytes(f);
    auto run=read(original);
    run->wake_wheel(true);
    run->two_queues(true);
    run->plan_method(PlanMethod::attributes);
    CHECK(bytes(run->freeze())==original);
    auto bad=f;
    bad.records.edit(0)[0]|=U64{1}<<62;
    THROWS_AS(std::runtime_error,read(bytes(bad)));
    bad=f;
    bad.tick=end+1;
    THROWS_AS(std::runtime_error,read(bytes(bad)));
    Executor pool(4);
    while (run->now()<end) {
        run->step(pool);
        const auto elapsed=run->now()-until;
        if (elapsed==close_at+1 || elapsed==reopen_at+1) {
            const auto data=bytes(run->freeze());
            run=read(data);
            run->wake_wheel(true);
            run->two_queues(true);
            run->plan_method(PlanMethod::departures);
            CHECK(bytes(run->freeze())==data);
        }
    }
    const auto final=bytes(run->freeze());
    auto restored=read(final);
    CHECK(run->audit()==restored->audit());
    CHECK(run->finish_open_waves().arrived==f.agents*shift_count);
    THROWS_AS(std::runtime_error,run->step(pool));
    CHECK(bytes(run->freeze())==final);
    std::cout<<"boundary_fixture=1 prefix_actions="<<actions<<" final_start="<<until
             <<" final_steps="<<end-until<<" final_tick="<<run->now()
             <<" final_digest="<<run->audit()<<" overrun_rejected=1\n";
}
// An eager list and the bounded window must represent the same command
// stream, including the city-zero exception used by the expanded viewer.
void bridge_window() {
    constexpr U32 count=4,days=25;
    for (U32 mask:{0u,1u,14u,15u}) {
        const BridgePlan plan{days,mask};
        Calendar eager,lazy;
        for (U32 d=0;d<days;++d) {
            const Tick base=Tick{d}*Crossing::cycle;
            for (U32 i=0;i<count;++i) {
                if (d) CHECK(eager.push({base,0,i,0,0}));
                if (mask&(1u<<i)) CHECK(eager.push({base+Crossing::close_at,0,i,0,1}));
            }
        }
        plan.reset(lazy,count);
        std::vector<Event> a,b;
        for (Tick t=0;t<Tick{days}*Crossing::cycle;++t) {
            CHECK(eager.pop(a) && lazy.pop(b) && a==b);
            plan.refill(lazy,count);
            CHECK(lazy.size()<=2*count*BridgePlan::window);
            if (t%Crossing::cycle==0 || t%Crossing::cycle==99 || t%Crossing::cycle==100 ||
                t%Crossing::cycle==Crossing::cycle-1) {
                Calendar restored(lazy.now());
                plan.reset(restored,count);
                CHECK(restored.snapshot()==lazy.snapshot());
                lazy=std::move(restored);
            }
        }
        CHECK(!eager.size() && !lazy.size());
    }
    Calendar last_day(BridgePlan::end_tick-Crossing::cycle);
    const BridgePlan full{BridgePlan::max_days,15};
    full.reset(last_day,count);
    CHECK(last_day.size()==8 && last_day.snapshot().back().tick==last_day.now()+Crossing::close_at);
    THROWS_AS(std::runtime_error,(BridgePlan{BridgePlan::max_days+1,15}.reset(last_day,count)));
    THROWS_AS(std::runtime_error,(BridgePlan{days,16}.reset(last_day,count)));
    CHECK(last_day.size()==8);
}
void rolling_save() {
    Executor serial(1),pool(4);
    Scenario s;
    s.initialize(100'000,1,BridgePlan::max_days,serial,true,0,1);
    s.set_closures(0);
    CHECK(s.calendar.size()==BridgePlan::window-1);
    for (U32 t=0;t<110;++t) s.step(serial);
    CHECK(!s.cities[0].blocked());
    auto encode=[](const Scenario::Frozen& image) {
        std::ostringstream stream(std::ios::binary);
        ArchiveWriter w(stream,image.header);
        image.save(w);
        w.finish();
        return stream.str();
    };
    auto decode=[](const std::string& data) {
        std::istringstream stream(data,std::ios::binary);
        ArchiveReader r(stream);
        return Scenario::load(r);
    };
    Scenario brief;
    brief.initialize(100'000,1,3,serial);
    const auto initial=brief.calendar.snapshot();
    brief.set_closures(0);
    CHECK(!brief.plan.days && brief.calendar.size()==2);
    auto restored=decode(encode(brief.snapshot()));
    restored->set_closures(1);
    CHECK(!restored->plan.days && restored->calendar.snapshot()==initial);
    const auto good=encode(s.snapshot());
    auto other=decode(good);
    CHECK(encode(other->snapshot())==good && other->plan.days==BridgePlan::max_days);
    auto broken=s.snapshot();
    broken.events.erase(broken.events.begin());
    THROWS_AS(std::runtime_error,decode(encode(broken)));
    broken=s.snapshot();
    broken.plan.mask=1;
    THROWS_AS(std::runtime_error,decode(encode(broken)));
    broken=s.snapshot();
    broken.groups.edit(0).column<4>()[0]=UINT64_MAX;
    THROWS_AS(std::runtime_error,decode(encode(broken)));
    broken=s.snapshot();
    broken.rows.edit(0).column<0>()[1]=broken.rows.page(0).column<0>()[0];
    THROWS_AS(std::runtime_error,decode(encode(broken)));
    broken=s.snapshot();
    broken.cities[0].stats[3]=UINT64_MAX;
    THROWS_AS(std::runtime_error,decode(encode(broken)));
    CHECK(encode(s.snapshot())==good);
    while (s.calendar.now()<Population::period+110) {
        s.step(serial);
        other->step(pool);
    }
    CHECK(!other->cities[0].blocked() && s.calendar.size()==BridgePlan::window-1);
    CHECK(encode(other->snapshot())==encode(s.snapshot()));
    s.set_closures(1);
    CHECK(s.calendar.size()==2*(BridgePlan::window-1));
    THROWS_AS(std::runtime_error,s.set_closures(2));
    CHECK(s.calendar.size()==2*(BridgePlan::window-1));
    Scenario beyond;
    THROWS_AS(std::runtime_error,beyond.initialize(100'000,1,BridgePlan::max_days+1,serial));
    CHECK(!beyond.population.rows.size());
}

void household() {
    // One family is visited only at the very last tick of each day.
    // Exercise every transfer including exhaustion, not the empty slices.
    Population people;
    Executor serial(1);
    people.initialize(4,serial);
    people.validate(0);
    for (Tick day=0;day<BridgePlan::max_days;++day) {
        const auto at=(day+1)*Population::period-1;
        if (day==0 || day+1==BridgePlan::max_days) people.validate(at);
        people.step(at,serial);
    }
    people.validate(BridgePlan::end_tick);
    CHECK(people.groups.page(0).column<0>()[0]==0);
    static_cast<void>(people.audit(BridgePlan::max_days));
    auto g=people.groups.edit(0);
    g.column<0>()[0]=UINT64_MAX;
    ++g.column<1>()[0]; // sum would still match after unsigned wrap
    THROWS_AS(std::runtime_error,people.validate(BridgePlan::end_tick));
    std::cout<<"household_updates=96000 exhausted=1 wrapped_balance_rejected=1\n";
}

void regional_credit() {
    Executor pool(1);
    constexpr U32 rows=600'000;
    Population people;
    people.initialize(rows,pool);
    regions::Fabric world(rows,4,true);
    world.initialize(people,true);
    for (Tick at=1;at<=2*Population::period;++at) {
        world.step(at,pool);
        if (at%Population::period==0) {
            world.check();
            static_cast<void>(world.audit(people,0));
        }
    }
    auto encoded=[&](const auto& image) {
        std::ostringstream sink(std::ios::binary);
        ArchiveWriter writer(sink,{7,rows,2*Population::period});
        U32 tag=1;
        image.write(writer,tag);
        writer.finish();
        return sink.str();
    };
    auto restore=[&](const std::string& data) {
        std::istringstream stream(data,std::ios::binary);
        ArchiveReader input(stream);
        regions::Fabric other(rows,4,true);
        U32 tag=1;
        other.read(input,tag,people);
        input.finish();
        CHECK(other.audit(people,0)==world.audit(people,0));
    };
    auto state=world.freeze();
    restore(encoded(state));
    state.stats[4]=UINT64_MAX;
    THROWS_AS(std::runtime_error,restore(encoded(state)));
    state=world.freeze();
    state.area[0]=UINT64_MAX;
    THROWS_AS(std::runtime_error,restore(encoded(state)));
    std::cout<<"regional_oracle_days=2 invalid_counters_rejected=2\n";
}
void migrate_live_plan() {
    constexpr U32 rows=600'000,cities=SessionData::cities;
    Executor workers(4);
    Scenario live;
    live.initialize(rows,cities,BridgePlan::legacy_days,workers,true,1,1,true,true,true);
    live.set_closures(14);
    for (U32 i=0;i<110;++i) live.step(workers);
    auto legacy=live.snapshot();
    // Old live archives carried the whole remaining 360-day agenda.
    // Recreate it independently of the rolling generator.
    legacy.header.schema&=~Scenario::with_plan;
    legacy.events.clear();
    for (U32 d=1;d<BridgePlan::legacy_days;++d) {
        const auto base=Tick{d}*Crossing::cycle;
        for (U32 i=0;i<cities;++i) legacy.events.push_back({base,0,i,0,0});
        for (U32 i=1;i<cities;++i) legacy.events.push_back({base+Crossing::close_at,0,i,0,1});
    }
    auto encode=[](const Scenario::Frozen& f) {
        std::ostringstream sink(std::ios::binary);
        ArchiveWriter w(sink,f.header);
        SessionData::write(w,f,false,no_link);
        w.finish();
        return sink.str();
    };
    auto decode=[](const std::string& bytes) {
        std::istringstream source(bytes,std::ios::binary);
        ArchiveReader r(source);
        auto result=SessionData::read(r,rows,true,true,true,true);
        r.finish();
        return result;
    };
    auto old=decode(encode(legacy));
    CHECK(!old.closure && old.world->plan==live.plan && old.world->header()==live.header());
    CHECK(old.world->calendar.snapshot()==live.calendar.snapshot());
    live.step(workers);
    old.world->step(workers);
    CHECK(encode(old.world->snapshot())==encode(live.snapshot()));
    legacy.events.pop_back();
    THROWS_AS(std::runtime_error,decode(encode(legacy)));
    auto recent=decode(encode(live.snapshot()));
    CHECK(!recent.closure && recent.world->plan==live.plan);
    auto invalid=live.snapshot();
    invalid.cities[0].home->stats[3]=UINT64_MAX;
    THROWS_AS(std::runtime_error,decode(encode(invalid)));
    std::cout<<"legacy_live=1 days="<<live.plan.days<<" entries="<<live.calendar.size()
             <<" missing_event_rejected=1 resumed=111\n";
}
} // namespace
int main() try {
    counters();
    bridge_window();
    rolling_save();
    household();
    regional_credit();
    migrate_live_plan();
    continuous();
    last_wave();
    std::cout<<"result=PASS\n";
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
