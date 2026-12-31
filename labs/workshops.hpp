#pragma once
#include "population.hpp"
#include "shipments.hpp"
#include "pulse.hpp"
#include "work_clock.hpp"
#include <array>
#include <span>

namespace lab {

// Optional stress model, one meter per four roster entries. In each detailed
// city, the first 10,000 are teams. Actual arrivals add a unit of rate at
// the end of the traffic tick. Other meters run a repeating independent job.
// This extension observes receipts, without consuming the baseline ledger.
class Workshops {
    static constexpr U32 period=Population::period;
    static_assert(period==Crossing::cycle && Crossing::roster%4==0 && Crossing::requests%4==0);
    static constexpr U32 stride=Crossing::roster/4,local=Crossing::requests/4;
    static constexpr U64 cutoff=800;
    U32 layout_=0,cities_=0;
    WorkClock jobs_;
    bool ordered_joins_=false;
    U64 sorts_{},ordered_{};
    struct Stats {
        U64 workers{},teams{},late{},cycles{},unused{},signature{};
        std::array<U64,6> fields() const {return {workers,teams,late,cycles,unused,signature};}
    } total_;
    // Each city writes one disjoint span. It remains valid until the next
    // call to that city's Transit::step. No pointer is part of the archive.
    std::vector<std::span<const Arrival>> arrivals_;
    std::vector<U32> joining_;
    std::vector<MeterEdit> edits_;
    bool detailed(U32 i) const noexcept {
        return i<cities_*stride && i%stride<local;
    }
    static U64 goal(U32 id) noexcept {return 2141+draw(88,id,0,0)%400;}
    pulse::Pulse cycle(U32 i) const {return {i,jobs_.size(),period,layout_-1};}
    static Meter repeating(const pulse::Pulse& p,Tick phase) {
        return {phase*p.speed,p.top,static_cast<std::int64_t>(p.speed)};
    }
    // The last of four arrivals must precede completion. The expanded
    // district sends each team from one home to a shared job. The measured
    // completion check below catches any failure of that timing assumption.
    static Tick arrival_limit(const Crossing& c) noexcept {return c.back?2200:600;}
    static Tick expected_finish(U32 id,Tick start,const Crossing& city,std::span<const Tick> known={}) {
        U64 sum=0;
        for (U32 k=0;k<4;++k) {
            const auto offset=(id%stride)*4+k;
            const Tick end=known.empty()?city.local[offset].finish:known[(id/stride)*Crossing::requests+offset];
            require(end>=start && end<start+arrival_limit(city),"missing team member");
            sum+=end+1;
        }
        return (sum+goal(id)+3)/4;
    }

public:
    // Observations are values, never references into the simulation. Only the
    // first detailed city is visible in this lab. All times are meter ticks.
    struct Team {
        U32 id{},mask{},arrived{},slots{};
        U64 value{},target{},done{},late{},cycles{};
        Tick time{},due{},forecast{},finish{};
        explicit operator bool() const noexcept {return slots!=0;}
        bool operator==(const Team&) const = default;
    };
    Team describe(const Crossing& city,U32 watch) const {
        require(watch<Crossing::requests && city.transport.now()==jobs_.now(),"invalid team view");
        const auto now=jobs_.now();
        const auto start=now?(now-1)/period*period:0;
        Team t;
        t.id=watch/4;
        t.slots=jobs_.size();
        t.target=goal(t.id);
        t.done=total_.teams;
        t.late=total_.late;
        t.cycles=total_.cycles;
        t.time=now;
        t.due=start+cutoff;
        const auto m=jobs_.at(t.id);
        t.value=m.value;
        for (U32 k=0;k<4;++k) {
            const auto at=city.local[t.id*4+k].finish;
            if (at<start || at>=now) continue;
            ++t.arrived;
            t.mask|=1u<<k;
        }
        if (m.rate>0) {
            // Only extrapolate the current rate. Do not look ahead at the
            // other journeys still in progress.
            const auto rate=static_cast<U64>(m.rate);
            t.forecast=now+(t.target-t.value+rate-1)/rate;
        } else if (t.arrived==4) {
            // Completed meters have already been recycled by step().
            t.finish=expected_finish(t.id,start,city);
            t.value=t.target;
        }
        return t;
    }
    void initialize(U32 layout,U32 groups,U32 count) {
        require((layout==1 || layout==2) && count && groups>=count*stride,"invalid workshops");
        layout_=layout;
        cities_=count;
        arrivals_.resize(count);
        {
            std::vector<Meter> initial(groups);
            for (U32 i=0;i<groups;++i) if (!detailed(i)) {
                const pulse::Pulse p(i,groups,period,layout-1);
                initial[i]=repeating(p,period-p.first);
            }
            jobs_.install(Meters(initial));
        }
        // Most jobs repeat at the same local phase every day. Prefer a
        // physical order that keeps simultaneous changes on fewer pages.
        if (layout==1) jobs_.pack();
    }
    // Runtime choice only. Not part of the canonical meter state.
    bool stream_cycles=false;
    void methods(bool fixed,bool ordered) {
        ordered_joins_=ordered;
        if (fixed) require(jobs_.activate(layout_,cities_),"non-periodic workload");
        else if (jobs_.recurring()) {
            jobs_.deactivate();
            if (layout_==1) jobs_.pack();
        }
    }
    U64 completions() const noexcept {return total_.cycles+total_.teams;}
    U64 sorted_batches() const noexcept {return sorts_;}
    U64 ordered_batches() const noexcept {return ordered_;}
    std::optional<Tick> due(U32 id) const {return jobs_.due(id);}
    void receive(U32 city,std::span<const Arrival> arrivals) noexcept { arrivals_[city]=arrivals; }
    void step(Tick now,std::span<const Crossing> cities,std::vector<U32>* teams=nullptr,
              proof::Production* log=nullptr,std::span<const Tick> known={}) {
        require(now==jobs_.now()+1 && cities.size()==cities_,"workshop clock drift");
        require(known.empty() || known.size()==cities_*Crossing::requests,"invalid team receipts");
        if (teams) teams->clear();
        const auto start=(now-1)/period*period;
        edits_.clear();
        if (log) {
            log->hits.clear();
            log->joins.clear();
        }
        auto finish=[&](const MeterHit& hit,bool fixed) {
            const auto i=hit.id;
            Meter after{};
            if (fixed) {
                // activate() checked these exact immutable cycles. The
                // entry carries the original speed, threshold and surplus.
                ++total_.cycles;
            } else if (detailed(i)) {
                require(hit.rate==4 && hit.target==goal(i) &&
                        expected_finish(i,start,cities[i/stride],known)==now,"team finish drift");
                if (teams) teams->push_back(i);
                ++total_.teams;
                total_.late+=now-start>cutoff;
            } else {
                const auto p=cycle(i);
                require(p.first==now-start && hit.rate==static_cast<std::int64_t>(p.speed) &&
                        hit.target==p.top && hit.unused==p.unused,"cycle drift");
                ++total_.cycles;
                after=repeating(p,0);
            }
            total_.unused+=hit.unused;
            total_.signature=mix64(total_.signature+draw(88,i,now,hit.unused));
            if (!fixed && (stream_cycles || !jobs_.fixed(i)))
                edits_.push_back({i,{hit.target,hit.target,0},after});
        };
        if (stream_cycles) {
            jobs_.visit_due(now,[&](const MeterHit& hit,bool fixed) {
                if (log) log->hits.push_back(hit);
                finish(hit,fixed);
            });
        } else {
            const auto completed=jobs_.advance(now);
            if (log) log->hits.assign(completed.begin(),completed.end());
            for (auto hit:completed) finish(hit,false);
        }
        require(jobs_.apply(edits_),"cannot restart job");
        joining_.clear();
        for (U32 c=0;c<cities_;++c) {
            for (const auto& a:arrivals_[c]) {
                require(a.finish+1==now && now-start<=arrival_limit(cities[c]) && a.id<Crossing::requests,
                        "late or invalid contributor");
                joining_.push_back(c*stride+static_cast<U32>(a.id)/4);
            }
            arrivals_[c]={};
        }
        if (!joining_.empty()) {
            total_.workers+=joining_.size();
            // Transit emits ids in order. The per-city mapping id/4 and
            // ordered city ranges preserve it, including repeated team ids.
            // External callers may provide an unordered span.
            if (ordered_joins_ && std::is_sorted(joining_.begin(),joining_.end())) ++ordered_;
            else {
                std::sort(joining_.begin(),joining_.end());
                ++sorts_;
            }
            edits_.clear();
            for (auto i:joining_) {
                if (edits_.empty() || edits_.back().id!=i) {
                    const auto m=jobs_.at(i);
                    edits_.push_back({i,m,{m.value,goal(i),m.rate}});
                }
                require(++edits_.back().after.rate<=4,"double arrival");
            }
            require(jobs_.apply(edits_),"cannot add worker");
            if (log) log->joins=edits_;
        }
        if (now%period==0) {
            const auto days=now/period;
            require(total_.workers==days*cities_*Crossing::requests &&
                    total_.teams*4==total_.workers &&
                    total_.cycles+total_.teams==days*jobs_.size(),"daily work drift");
        }
    }
    U64 signature() const noexcept {
        U64 key=0;
        for (auto v:total_.fields()) key=mix64(key+v);
        return key;
    }

    // Independent analytical values at any tick, including a partially
    // assembled team and just-completed or not-yet-started work.
    U64 audit(Tick now,std::span<const Crossing> cities,std::span<const Shipments> freight) const {
        require(jobs_.now()==now && cities.size()==cities_ && freight.size()==cities_,
                "wrong workshop dimensions");
        const Tick days=now?(now-1)/period:0,start=days*period,phase=now-start;
        U64 teams=days*cities_*local,workers=teams*4,late=0;
        U64 cycles=days*(jobs_.size()-cities_*local),active=0,delivered=0,inputs=0;
        for (const auto& f:freight) {delivered+=f.delivered;inputs+=f.received;}
        for (U32 i=0;i<jobs_.size();++i) {
            Meter m{};
            if (detailed(i)) {
                const auto& city=cities[i/stride];
                for (U32 k=0;k<4;++k) {
                    const auto end=city.local[(i%stride)*4+k].finish;
                    if (end<start || end==UINT64_MAX) continue;
                    require(end<now && end<start+arrival_limit(city),"impossible arrival");
                    ++workers;
                    ++m.rate;
                    m.value+=now-end-1;
                    m.target=goal(i);
                }
                if (m.rate && m.value>=m.target) {
                    require(m.rate==4,"early team completion");
                    ++teams;
                    late+=expected_finish(i,start,city)>start+cutoff;
                    m={};
                }
            } else {
                auto p=cycle(i);
                cycles+=phase>=p.first;
                m=repeating(p,(phase+period-p.first)%period);
            }
            require(jobs_.at(i)==m,"incorrect progress after resume");
            active+=m.rate!=0;
        }
        require(teams==total_.teams && workers==total_.workers && cycles==total_.cycles &&
                active==jobs_.active() && workers==delivered && inputs>=10*teams &&
                total_.late>=late && total_.late<=days*cities_*local+late &&
                total_.unused<=16*(cycles+teams),"incorrect work counters");
        return signature();
    }
    void report() const {
        std::cout<<"workshops="<<jobs_.size()<<" layout="<<layout_<<" arrivals="<<total_.workers
                 <<" team_jobs="<<total_.teams<<" deadline="<<cutoff<<" late_jobs="<<total_.late
                 <<" independent_jobs="<<total_.cycles<<" unused_work="<<total_.unused
                 <<" work_digest="<<signature()<<'\n';
    }
    struct Frozen {
        WorkClock::Frozen state;
        U32 layout;
        std::array<U64,6> counts;
        void write(ArchiveWriter& w,U32& tag) const {
            state.write(w,tag++);
            w.begin({tag++,1,4+8*counts.size()});
            w.integer(layout);
            w.array<U64>(counts);
            w.end();
        }
    };
    Frozen freeze() const {return {jobs_.freeze(),layout_,total_.fields()};}
    void read(ArchiveReader& r,U32& tag,U32 groups,std::span<const Crossing> cities,
              std::span<const Shipments> freight) {
        jobs_.install(Meters::read(r,tag++,groups));
        std::array<U64,6> c{};
        require(jobs_.size()==groups && r.expect(tag++).bytes==4+8*c.size(),"invalid job count");
        layout_=r.integer<U32>();
        require(layout_==1 || layout_==2,"invalid job layout");
        r.array<U64>(c);
        r.end();
        total_={c[0],c[1],c[2],c[3],c[4],c[5]};
        cities_=static_cast<U32>(cities.size());
        arrivals_.resize(cities_);
        audit(r.info().tick,cities,freight);
        if (layout_==1) jobs_.pack();
    }
};
} // namespace lab
