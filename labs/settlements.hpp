#pragma once
#include "bands.hpp"
#include "district_sites.hpp"
#include <meridian/calendar.hpp>
#include <meridian/block_store.hpp>
#include <meridian/archive.hpp>
#include <meridian/transit.hpp>
#include <meridian/local_transit.hpp>

#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <utility>
#include <variant>

namespace lab::daily {
using namespace meridian;

// This layout occupies a 3x3 intersection grid on the main streets of each
// fixture village. A node is a public meeting point, not a house or a bed.
constexpr U32 side=3,nodes=side*side,half=Population::period/2;
constexpr U32 rush=40,close_at=19,reopen_at=73,limit=600;
constexpr U32 shift_count=720;
constexpr U32 solar_spread=Population::period/24;
constexpr std::array<std::pair<U32,U32>,12> streets{{
    {3,4},{4,5},{0,1},{1,2},{6,7},{7,8},
    {0,3},{3,6},{1,4},{4,7},{2,5},{5,8}
}};
constexpr auto edge_count=streets.size()*2;
constexpr std::pair<U32,U32> ends(LinkId edge) {
    auto [a,b]=streets[edge/2];
    return edge%2?std::pair{b,a}:std::pair{a,b};
}
struct Address {
    U32 district;
    Range agents;
    U32 phase;
    bool home_first;
    bool gated() const noexcept { return district%4==0; }
    bool going_home(Tick wave) const noexcept { return home_first==(wave%2==1); }
    Tick begins(Tick wave) const noexcept { return half*wave+phase; }
    Tick ordinal(Tick at) const noexcept { return at<phase?0:(at-phase)/half; }
    U32 started(Tick at) const noexcept {
        const auto begin=begins(ordinal(at));
        return at<=begin?0u:static_cast<U32>(std::min<Tick>(rush,at-begin)*count()/rush);
    }
    U32 count() const noexcept { return agents.size(); }
    Tick departs(U32 id,Tick wave) const noexcept {
        return begins(wave)+((id+1)*rush-1)/count();
    }
    // Local phase follows longitude. Work in progress can span either
    // global midnight or noon. The first wave starts on or after tick 0.
    static Address make(U32 district,Range agents,U32 stagger) {
        const auto center=district_sites().centers.at(district);
        const auto angle=std::atan2(center.x,center.z)/(2.*std::numbers::pi);
        const auto solar=static_cast<U32>(std::llround((1.25-angle)*Population::period));
        const auto offset=static_cast<U32>(draw(772,district,0,1)%(2*stagger+1));
        const auto local=(solar+Population::period+offset-stagger)%Population::period;
        return {district,agents,local%half,local<half};
    }
    Passage road(LinkId edge,bool closed=false) const noexcept {
        const auto key=draw(0x831,district,edge/2,0);
        const auto main=edge<2;
        const auto speed=main?3u:4u+static_cast<U32>(key%4);
        const auto width=main?(gated()?22u:6u):3u+static_cast<U32>(key>>8)%5;
        return {speed,main && closed?0u:width};
    }
    std::vector<Link> roads(bool closed=false) const {
        std::vector<Link> out;
        out.reserve(edge_count);
        for (LinkId i=0;i<edge_count;++i) {
            const auto [a,b]=ends(i);
            out.push_back({a,b,road(i,closed)});
        }
        return out;
    }
    Timetable table() const {
        if (!gated()) return {};
        return {{{0,10,{0,4}},{1,10,{2,6}}}};
    }
};

// A personal travel record occupies eight bytes. A decision can read only
// this completed history, never a future edit, a camera or a queue estimate.
struct Memory {
    U32 count,wait,line,changes,arrival;
    static Memory from(U64 bits) noexcept {
        return {static_cast<U32>(bits&1023),static_cast<U32>((bits>>10)&1023),
            static_cast<U32>((bits>>20)&3),static_cast<U32>((bits>>22)&1023),
            static_cast<U32>(bits>>32)};
    }
    U64 bits() const noexcept {
        return count|(wait<<10)|(line<<20)|(changes<<22)|(U64{arrival}<<32);
    }
};
struct Plan {
    Request trip;
    U32 line;
    bool changed;
};
inline Plan plan(const Address& site,U32 id,Memory memory,Tick wave) noexcept {
    const auto key=draw(0x67d,site.agents.begin+id,0,0);
    const U32 home=static_cast<U32>(key%side)*side;
    const U32 old=memory.count?memory.line:static_cast<U32>((key>>8)%side);
    const bool back=site.going_home(wave);
    const bool revise=!back && memory.wait>=4;
    const auto line=revise?(old+1+static_cast<U32>((key>>20)&1))%side:old;
    const auto other=line*side+side-1;
    return {{id,back?other:home,back?home:other,UINT32_MAX,(key>>24)%23==0?0u:1u},line,revise};
}

struct Totals {
    U64 sent{},arrived{},wait{},travel{},hops{},changes{},digest{};
    bool operator==(const Totals&) const=default;
    Totals& operator+=(const Totals& b) noexcept {
        sent+=b.sent; arrived+=b.arrived; wait+=b.wait; travel+=b.travel;
        hops+=b.hops; changes+=b.changes; digest+=b.digest;
        return *this;
    }
};
struct Work {
    Tick next{};
    Totals delta{};
    U32 queued{},moving{};
};
using Records=std::vector<U64>;
using Histories=BlockStore<Records>;
// The general solver is kept as a differential reference. The layout
// includes only unit trips of one access class, short passages and fixed
// schedules. It fits the compact solver without changing the save format.
class LocalFlow {
    using Solver=std::variant<LocalTransit,Transit>;
    Solver solver;
    static Solver create(const Address& place,bool compact) {
        if (compact) return LocalTransit(nodes,place.roads(),place.count(),place.table());
        Transit full(nodes,place.roads(),8);
        if (place.gated()) full.set_timetable(place.table());
        return full;
    }
public:
    LocalFlow(const Address& place,bool compact):solver(create(place,compact)) {}
    template<class F> auto run(F&& f) {return std::visit(std::forward<F>(f),solver);}
    bool restore(const TransitState& state) {return run([&](auto& t){return t.restore(state);});}
    bool skip_to(Tick at) {return run([&](auto& t){return t.skip_to(at);});}
    Tick next_action() const {return std::visit([](auto& t){return t.next_action();},solver);}
    Traffic counts() const {return std::visit([](auto& t){return t.counts();},solver);}
    TransitState snapshot() const {return std::visit([](auto& t){return t.snapshot();},solver);}
    void copy_journeys(std::vector<Journey>& rows) const {
        std::visit([&](auto& t){t.copy_journeys(rows);},solver);
    }
};
struct Town {
    Address place;
    std::optional<LocalFlow> flow;
    explicit Town(Address at) : place(at) {
        require(at.count()>=rush && at.count()<=1000,"local shift bounds");
    }
    void enter(Tick now,bool compact) {
        flow.emplace(place,compact);
        require(flow->skip_to(now),"cannot start local network");
    }
    // A dense reference keeps all networks alive and calls step every
    // tick. Sleeping networks can go away completely after the last trip.
    Work step(Histories::Writer records,Tick now,bool dense,bool compact=true) {
        const auto wave=place.ordinal(now),begin=place.begins(wave);
        if (!flow) {
            require(now==begin || dense,"woke a town too late");
            enter(now,compact);
        }
        auto result=flow->run([&](auto& transit){return advance(transit,records,now,dense,wave,begin);});
        if (!dense && result.next==place.begins(wave+1)) flow.reset();
        return result;
    }
    template<class Solver>
    Work advance(Solver& transit,Histories::Writer records,Tick now,bool dense,Tick wave,Tick begin) {
        require(dense?transit.now()==now:transit.skip_to(now),"skipped a local action");
        if (now==begin+close_at || now==begin+reopen_at) {
            const auto closed=now==begin+close_at;
            transit.change(0,place.road(0,closed));
            transit.change(1,place.road(1,closed));
        }
        Work result;
        auto& delta=result.delta;
        if (now>=begin && now<begin+rush) {
            auto part=periodic_slice(place.count(),now-begin,rush);
            for (U32 id=part.begin;id<part.end;++id) {
                auto m=Memory::from(records.read()[id]);
                require(m.count==wave && now==place.departs(id,wave),"duplicate shift");
                require(transit.submit(plan(place,id,m,wave).trip),"invalid village trip");
            }
            delta.sent=part.size();
        }
        const auto arrivals=transit.step();
        auto* updated=arrivals.empty()?nullptr:records.edit().data();
        for (const auto& a:arrivals) {
            const auto id=static_cast<U32>(a.id);
            auto& word=updated[id];
            auto m=Memory::from(word);
            require(a.finish==now && a.start==place.departs(id,wave) && m.count==wave &&
                    now-begin<limit && a.hops>=2 && a.waited<now-a.start,"invalid village arrival");
            const auto decision=plan(place,id,m,wave);
            word=Memory{m.count+1,static_cast<U32>(a.waited),decision.line,
                m.changes+static_cast<U32>(decision.changed),static_cast<U32>(now+1)}.bits();
            ++delta.arrived;
            delta.wait+=a.waited;
            delta.travel+=now-a.start;
            delta.hops+=a.hops;
            delta.changes+=decision.changed;
            delta.digest+=mix64(word+mix64(place.agents.begin+id)+mix64(a.hops));
        }
        const auto count=transit.counts();
        require(!count.pending && !count.blocked,"unreachable village destination");
        result.queued=static_cast<U32>(count.queued);
        result.moving=static_cast<U32>(count.moving);
        if (dense) result.next=now+1;
        else if (now+1<begin+rush) result.next=now+1;
        else if (count.total()) {
            result.next=transit.next_action();
            if (now<begin+reopen_at) result.next=std::min(result.next,begin+reopen_at);
            require(result.next>now && result.next<begin+limit,"undrained shift");
        } else {
            result.next=place.begins(wave+1);
        }
        return result;
    }
};

struct Load {
    U32 queued{},moving{};
    U32 total() const noexcept { return queued+moving; }
    bool operator==(const Load&) const=default;
};
class Settlements {
    DistrictBands bands_;
    bool dense_,compact_;
    std::vector<Town> towns_;
    Histories records_;
    std::vector<Histories::Writer> writers_;
    Calendar clock_;
    std::vector<Event> events_;
    std::vector<Work> results_;
    std::vector<Load> loads_;
    U64 signature_=0,agents_=0;
    Totals totals_;
    Load active_;
    U64 visited_{},peak_{},peak_waiting_{};
    void book(U32 i,Tick at) {
        require(clock_.push({at,0,i,0,0}),"invalid local wake");
    }
public:
    explicit Settlements(DistrictBands layout,bool dense=false,bool compact=true)
        :bands_(layout),dense_(dense),compact_(compact && !dense),clock_(0,half+1) {
        const auto& [rows,places,large,share,stagger,offsets]=bands_;
        require(places>large && places<=DistrictSites::capacity && share>0 && share<=100 &&
                large<=16 && layout.valid_offsets() && rows==places*1000 && rows>large*Crossing::roster && stagger<=half,"invalid local profile");
        const auto n=places-large;
        signature_=draw(0x7d52,places,large,share);
        towns_.reserve(n);
        records_.reserve(n);
        loads_.resize(n);
        events_.reserve(n/10);
        results_.reserve(n/10);
        for (U32 i=0;i<n;++i) {
            const auto id=large+i;
            const auto at=Address::make(id,layout.workers(id),stagger);
            towns_.emplace_back(at);
            records_.emplace_back(at.count());
            book(i,dense?0:at.phase);
            agents_+=at.count();
            signature_=mix64(signature_+draw(572,id,at.phase,at.home_first));
            if (offsets) signature_=mix64(signature_+draw(0x6c5,id,at.agents.begin,at.count()));
        }
    }
    Tick now() const noexcept { return clock_.now(); }
    U64 agents() const noexcept { return agents_; }
    U64 fingerprint() const noexcept { return signature_; }
    const DistrictBands& bands() const noexcept { return bands_; }
    bool weighted() const noexcept { return !!bands_.offsets; }
    U64 visited() const noexcept { return visited_; }
    const Totals& totals() const noexcept { return totals_; }
    Load active() const noexcept { return active_; }
    std::span<const Town> towns() const noexcept { return towns_; }
    const Records& records(U32 index) const {return records_.at(index);}
    std::span<const Load> loads() const noexcept { return loads_; }
    U32 first() const noexcept { return bands_.large; }
    void step(Executor& pool) {
        const auto tick=now();
        require(tick<half*shift_count && clock_.pop(events_),"invalid local clock");
        const auto n=static_cast<U32>(events_.size());
        results_.resize(n);
        // One wake per town. Detach only the touched directories here.
        // A town forks its own history only upon an actual arrival.
        writers_.reserve(n);
        for (const auto& e:events_) writers_.push_back(records_.prepare(e.source));
        pool.run(n,12,[&](U32,Range r) {
            for (U32 k=r.begin;k<r.end;++k)
                results_[k]=towns_[events_[k].source].step(writers_[k],tick,dense_,compact_);
        });
        writers_.clear();
        for (U32 k=0;k<n;++k) {
            auto id=events_[k].source;
            const auto& r=results_[k];
            auto& old=loads_[id];
            require(old.total()+r.delta.sent==r.delta.arrived+r.queued+r.moving,
                "local queue and traffic counts do not balance");
            active_.queued=active_.queued-old.queued+r.queued;
            active_.moving=active_.moving-old.moving+r.moving;
            old={r.queued,r.moving};
            totals_+=r.delta;
            book(id,r.next);
        }
        require(totals_.sent==totals_.arrived+active_.total() &&
            clock_.size()==towns_.size(),"village activity balance");
        visited_+=n;
        peak_=std::max<U64>(peak_,active_.total());
        peak_waiting_=std::max<U64>(peak_waiting_,active_.queued);
    }
    U64 audit() const {
        require(now() && now()%half==0,"audit outside global half-day boundary");
        U64 summary=0,changes=0,counted=0,sent=0,live=0;
        std::vector<Journey> trips;
        for (U32 i=0;i<towns_.size();++i) {
            const auto& town=towns_[i];
            const auto& history=records_[i];
            auto at=town.place;
            const auto wave=at.ordinal(now());
            const auto started=at.started(now());
            sent+=wave*at.count()+started;
            trips.clear();
            if (town.flow) town.flow->copy_journeys(trips);
            live+=trips.size();
            auto it=trips.begin();
            for (U32 id=0;id<at.count();++id) {
                const auto word=history[id];
                const auto m=Memory::from(word);
                const bool away=it!=trips.end() && it->request.id==id;
                require(m.count==wave+(id<started && !away) && m.arrival<=now() &&
                    m.line<side && m.wait<limit && (m.count?
                    m.arrival>at.departs(id,m.count-1)+m.wait+1 &&
                    m.arrival<=at.begins(m.count-1)+limit:!word),"missed resident activity");
                if (away) {
                    require(it->request==plan(at,id,m,wave).trip &&
                            it->start==at.departs(id,wave),"incorrect occupant");
                    summary+=mix64((U64{it->link}<<32)+id+mix64(it->ready)+mix64(it->due));
                    ++it;
                }
                changes+=m.changes;
                counted+=m.count;
                summary+=mix64(mix64(at.agents.begin+id)+word);
            }
            require(it==trips.end() && history.size()==at.count(),"wrong worker count");
        }
        require(changes==totals_.changes && counted==totals_.arrived && sent==totals_.sent &&
            live==active_.total() && live+counted==sent,"personal decisions do not add up");
        return mix64(summary+mix64(totals_.digest)+signature_);
    }
    // Standalone proof only. Finish all waves begun before a global
    // boundary on independent copies. Do not edit or fast-forward the world.
    Totals finish_open_waves() const {
        require(now() && now()%half==0,"invalid tail boundary");
        auto full=totals_;
        const Tick expected=now()/half;
        auto histories=records_.snapshot();
        for (U32 i=0;i<towns_.size();++i) {
            const auto& source=towns_[i];
            const auto at=source.place;
            if (!source.flow || !source.flow->counts().total()) continue;
            Town copy(at);
            auto local=histories.prepare(i);
            copy.flow.emplace(at,compact_);
            require(copy.flow->restore(source.flow->snapshot()) &&
                    copy.flow->skip_to(now()),"cannot fork late shift");
            for (Tick t=now();t<at.begins(expected-1)+limit;++t) {
                if (t>=at.begins(expected-1)+rush && !copy.flow->counts().total()) break;
                full+=copy.step(local,t,true).delta;
            }
            require(!copy.flow->counts().total(),"unfinished settlement tail");
            for (auto word:local.read())
                require(Memory::from(word).count==expected,"missed late participant");
        }
        require(full.arrived==agents_*expected && full.sent==full.arrived,"dropped local shift");
        return full;
    }
    void report() const {
        auto t=totals_;
        std::cout<<"districts="<<towns_.size()<<" agents="<<agents_<<" share="<<bands_.share<<" stagger="<<bands_.stagger
            <<" signature="<<signature_<<" sent="<<t.sent<<" arrived="<<t.arrived
            <<" hops="<<t.hops<<" travel_ticks="<<t.travel<<" wait_ticks="<<t.wait
            <<" changed="<<t.changes<<" arrival_digest="<<t.digest<<'\n'
            <<"visited="<<visited_<<" possible="<<now()*towns_.size()
            <<" peak_active="<<peak_<<" peak_queued="<<peak_waiting_
            <<" memory_bytes="<<agents_*sizeof(U64)<<'\n';
    }
    // Keep only occupied networks. Clock, reverse trees, graph topology and
    // the wake calendar are derived. Each street is reproducible from the
    // content signature, absolute time and settlement id.
    struct Frozen {
        Histories records;
        Tick tick{};
        U64 signature{},agents{};
        Totals totals{};
        // Workers own contiguous, disjoint ranges. The serialized form
        // does not contain any partition or worker identifiers.
        static constexpr U32 grain=512;
        static constexpr U32 fields=9;
        struct Slice {
            // Same nine words per live passenger as on disk. One vector
            // for the entire slice, with no per-town journey allocations.
            std::vector<U32> counts,words;
            void write(ArchiveWriter& w,const Histories& memory,U32 first) const {
                auto rest=std::span<const U32>(words);
                for (auto n:counts) {
                    require(n<=rest.size()/fields,"incomplete local snapshot");
                    w.integer(n);
                    w.array<U64>(memory.at(first++));
                    // Preserve the original per-traveller pack boundaries.
                    // Large arrays have a distinct physical framing even
                    // when their canonical bytes are identical.
                    for (U32 i=0;i<n;++i) {
                        w.array<U32>(rest.first(fields));
                        rest=rest.subspan(fields);
                    }
                }
                require(rest.empty(),"extra local records");
            }
        };
        U32 count{};
        std::vector<Slice> slices;
        void write(ArchiveWriter& w,U32 tag) const {
            require(w.info().tick==tick,"wrong local capture time");
            const auto& t=totals;
            const std::array<U64,10> head{signature,agents,t.sent,t.arrived,t.wait,
                t.travel,t.hops,t.changes,t.digest,t.sent-t.arrived};
            w.begin({tag,1,80+count*4ULL+agents*8+head.back()*36});
            w.array<U64>(head);
            require(records.size()==count,"invalid local directory");
            for (U32 i=0;i<slices.size();++i) slices[i].write(w,records,i*grain);
            w.end();
        }
    };
    // Prepare once at the barrier. The host may schedule the individual
    // jobs on the same executor as the large cities and regional snapshots.
    U32 prepare(Frozen& out) const {
        out.tick=now();
        out.signature=signature_;
        out.agents=agents_;
        out.totals=totals_;
        out.records=records_.snapshot();
        out.count=static_cast<U32>(towns_.size());
        const auto n=(out.count+Frozen::grain-1)/Frozen::grain;
        out.slices.resize(n);
        return n;
    }
    void capture(Frozen& out,U32 job) const {
        auto& slice=out.slices[job];
        const auto first=job*Frozen::grain;
        const auto end=std::min(out.count,first+Frozen::grain);
        slice.counts.resize(end-first);
        U32 total=0,peak=0;
        for (U32 i=first;i<end;++i) {
            const auto n=loads_[i].total();
            slice.counts[i-first]=n;
            total+=n;
            peak=std::max(peak,n);
        }
        auto& words=slice.words;
        words.clear();
        words.reserve(total*Frozen::fields);
        std::vector<Journey> active;
        active.reserve(peak);
        for (U32 i=first;i<end;++i) {
            const auto n=slice.counts[i-first];
            if (!n) continue;
            towns_[i].flow->copy_journeys(active);
            require(active.size()==n,"local load changed during snapshot");
            for (const auto& j:active) {
                const std::array<U32,Frozen::fields> row{static_cast<U32>(j.request.id),
                    j.node,j.link,static_cast<U32>(j.stage),static_cast<U32>(j.ready),
                    static_cast<U32>(j.entered),static_cast<U32>(j.due),
                    static_cast<U32>(j.waited),static_cast<U32>(j.hops)};
                words.insert(words.end(),row.begin(),row.end());
            }
        }
    }
    Frozen freeze() const {
        Frozen out;
        const auto n=prepare(out);
        for (U32 i=0;i<n;++i) capture(out,i);
        return out;
    }
    // Only decode into a fresh candidate. The owner checks the archive
    // footer and all other world records before replacing the live state.
    static std::unique_ptr<Settlements> read(ArchiveReader& r,U32 tag,DistrictBands layout) {
        const auto tick=r.info().tick;
        require(tick<=Tick{half}*shift_count,"local time outside test horizon");
        static_cast<void>(r.expect(tag));
        std::array<U64,10> head;
        r.array<U64>(head);
        auto out=std::make_unique<Settlements>(layout);
        auto& p=*out;
        const auto [signature,agents,sent,arrived,wait,travel,hops,changes,digest,active]=head;
        require(signature==p.signature_ && agents==p.agents_ && active<=agents &&
                r.remaining()==p.towns_.size()*4ULL+agents*8+active*36 &&
                sent<=agents*shift_count && arrived<=sent && sent-arrived==active &&
                wait<=travel && travel<=arrived*limit && hops>=2*arrived && hops<=travel-wait &&
                changes<=arrived,"invalid village totals");
        p.totals_={sent,arrived,wait,travel,hops,changes,digest};
        p.clock_=Calendar(tick,half+1);
        U64 counted=0,revised=0,submitted=0;
        for (U32 i=0;i<p.towns_.size();++i) {
            auto& town=p.towns_[i];
            const auto place=town.place;
            const auto wave=place.ordinal(tick);
            const auto begin=place.begins(wave);
            const auto started=place.started(tick);
            submitted+=wave*place.count()+started;
            auto& records=p.records_.edit(i);
            const auto n=r.integer<U32>();
            require(n<=started && (n || !started || started==place.count()) &&
                    (!n || tick<begin+limit),"invalid local traffic count");
            r.array<U64>(records);
            std::vector<Journey> trips;
            trips.reserve(n);
            for (U32 k=0;k<n;++k) {
                std::array<U32,9> v;
                r.array<U32>(v);
                const auto [id,node,edge,status,ready,entered,due,waited,depth]=v;
                require(id<started && (!k || trips.back().request.id<id) &&
                    node<nodes && edge<edge_count &&
                    (status==static_cast<U32>(Stage::queued) || status==static_cast<U32>(Stage::moving)),
                    "invalid local traveller");
                const auto prior=Memory::from(records[id]);
                const auto request=plan(place,id,prior,wave).trip;
                const auto stage=static_cast<Stage>(status);
                if (stage==Stage::moving) {
                    require(due>=entered && due-entered==place.road(edge).ticks &&
                        (edge>=2 || entered<begin+close_at || entered>=begin+reopen_at),
                        "invalid local admission");
                    if (edge<2 && place.gated())
                        require(entered%10==edge*2 || entered%10==edge*2+4,"invalid local gate");
                }
                trips.push_back({request,node,stage,edge,place.departs(id,wave),
                                 ready,entered,due,waited,depth});
            }
            auto it=trips.begin();
            for (U32 id=0;id<records.size();++id) {
                const auto word=records[id];
                const auto item=Memory::from(word);
                const bool away=it!=trips.end() && it->request.id==id;
                if (away) ++it;
                require(item.count==wave+(id<started && !away) && item.changes<=item.count &&
                        item.line<side && item.wait<limit && item.arrival<=tick,
                        "wrong resident history");
                if (!item.count) require(!word,"unearned resident memory");
                else {
                    const auto prev=item.count-1;
                    const auto start=place.departs(id,prev);
                    require(item.arrival<=place.begins(prev)+limit &&
                        item.arrival>start+item.wait+1,"impossible local elapsed time");
                }
                counted+=item.count;
                revised+=item.changes;
            }
            Tick wake=place.begins(wave+1);
            if (tick<=begin) wake=begin;
            if (n) {
                const bool closed=tick>begin+close_at && tick<=begin+reopen_at;
                town.flow.emplace(place,p.compact_);
                require(town.flow->restore({tick,nodes,place.roads(closed),std::move(trips),
                    place.table()}),"bad village network");
                const auto c=town.flow->counts();
                p.loads_[i]={static_cast<U32>(c.queued),static_cast<U32>(c.moving)};
                p.active_.queued+=p.loads_[i].queued;
                p.active_.moving+=p.loads_[i].moving;
                wake=tick<begin+rush?tick:town.flow->next_action();
                if (closed) wake=std::min(wake,begin+reopen_at);
                require(wake>=tick && wake<begin+limit,"invalid restored village action");
            }
            p.book(i,wake);
        }
        r.end();
        require(counted==arrived && revised==changes && submitted==sent && p.active_.total()==active,
                "village accounts disagree");
        p.peak_=active;
        p.peak_waiting_=p.active_.queued;
        return out;
    }
};
} // namespace lab::daily
