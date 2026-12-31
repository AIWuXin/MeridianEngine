#pragma once
#include "bands.hpp"
#include "district_sites.hpp"
#include "step_log.hpp"
#include "town_profile.hpp"
#include "bridge_plan.hpp"
#include "wake_wheel.hpp"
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
constexpr U32 shift_count=BridgePlan::max_days*2;
constexpr Tick legacy_until=Tick{BridgePlan::legacy_days}*Population::period;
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

// Keep the original word through trip 1023. For later trips the high bit
// is a tag. The wave base is already known from the completed trip count.
// Its local phase is in [0,half) and the receipt is at most 'limit' ticks
// after that phase. A 12-bit offset therefore reconstructs absolute time.
struct Memory {
    U32 count,wait,line,changes,arrival;
    static constexpr U64 wide=U64{1}<<63;
    static constexpr U32 mask=(1u<<18)-1;
    static_assert(shift_count<=mask && half+limit<=4096 && limit<=1024);
    static_assert(Tick{half}*shift_count+limit<0x8000'0000ULL);
    static Memory from(U64 word) noexcept {
        if (!(word&wide))
            return {static_cast<U32>(word&1023),static_cast<U32>((word>>10)&1023),
                static_cast<U32>((word>>20)&3),static_cast<U32>((word>>22)&1023),
                static_cast<U32>(word>>32)};
        const auto n=static_cast<U32>(word&mask);
        const auto offset=static_cast<U32>((word>>48)&4095);
        return {n,static_cast<U32>((word>>36)&1023),static_cast<U32>((word>>46)&3),
            static_cast<U32>((word>>18)&mask),n?(n-1)*half+offset:0u};
    }
    U64 bits() const {
        require(count<=shift_count && changes<=count && line<side && wait<limit,
                "local memory outside range");
        if (!count) {
            require(!wait && !line && !arrival,"empty local history has data");
            return 0;
        }
        const auto base=(count-1)*half;
        require(arrival>base && arrival-base<half+limit,"invalid local receipt time");
        if (count<1024)
            return count|(wait<<10)|(line<<20)|(changes<<22)|(U64{arrival}<<32);
        return wide|count|(U64{changes}<<18)|(U64{wait}<<36)|(U64{line}<<46)|
               (U64{arrival-base}<<48);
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

// The general scalar plan above remains the reference, including on load
// and audit. Only the four results of the immutable draw fit in this byte.
struct Traits {
    std::uint8_t bits;
    static Traits make(U32 slot) noexcept {
        const U64 key=draw(0x67d,slot,0,0);
        return {static_cast<std::uint8_t>(key%3|((key>>8)%3)<<2|((key>>20)&1)<<4|
                                         ((key>>24)%23==0?0u:32u))};
    }
    Plan decide(const Address& site,U32 id,Memory memory,Tick wave) const noexcept {
        const U32 home=(bits&3u)*side;
        const U32 old=memory.count?memory.line:(bits>>2)&3u;
        const bool back=site.going_home(wave);
        const bool revise=!back && memory.wait>=4;
        const U32 line=revise?(old+1+((bits>>4)&1u))%side:old;
        const U32 other=line*side+side-1;
        return {{id,back?other:home,back?home:other,UINT32_MAX,(bits>>5)&1u},line,revise};
    }
};
static_assert(sizeof(Traits)==1 && side==3);

// Alternative experiment: hold the departure's actual choice only until
// delivery. Rebuild that choice from the prior receipt for in-flight loads.
struct Choice {
    std::uint8_t bits=UINT8_MAX;
    void remember(const Plan& p) {
        require(bits==UINT8_MAX,"duplicate departure decision");
        bits=static_cast<std::uint8_t>(p.line|(p.changed?4u:0u));
    }
    std::pair<U32,bool> finish() {
        require(bits!=UINT8_MAX,"missing departure decision");
        const auto saved=std::exchange(bits,static_cast<std::uint8_t>(UINT8_MAX));
        return {saved&3u,(saved&4u)!=0};
    }
};
static_assert(sizeof(Choice)==1);
using Decisions=std::unique_ptr<Choice[]>;
enum class PlanMethod {compute,attributes,departures};
struct Planning {
    const Traits* traits{};
    Decisions* trips{};
    bool mask{},arrivals{};
    Plan get(const Address& site,U32 id,Memory m,Tick wave) const noexcept {
        return traits?traits[id].decide(site,id,m,wave):plan(site,id,m,wave);
    }
    std::pair<U32,bool> receipt(const Address& site,U32 id,Memory m,Tick wave) const {
        if (trips) return (*trips)[id].finish();
        const auto p=get(site,id,m,wave);
        return {p.line,p.changed};
    }
};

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
using WakeWheel=TownWakes<half,Work>;
using Records=std::vector<U64>;
using Histories=BlockStore<Records>;

// Cache only drained compact arenas. One owner per logical block, with
// separate slots for the two static graph/timetable layouts. Nothing here
// is observed by the archive, used for routing or shared between worlds.
struct alignas(64) FlowCache {
    static constexpr U32 blocks=128,slots=4;
    static constexpr U64 max_payload=48u<<10;
    std::array<std::optional<LocalTransit>,slots> idle;
    auto bins(bool gated) {
        auto all=std::span{idle};
        return gated?all.first(1):all.subspan(1);
    }
    LocalTransit take(const Address& place,Tick now,BlockTime* stats) {
        for (auto& slot:bins(place.gated())) if (slot) {
            std::array<Passage,edge_count> roads;
            for (U32 i=0;i<edge_count;i+=2) roads[i]=roads[i+1]=place.road(i);
            // Endpoints and departure phases belong to the bin. All costs,
            // permissions, active ids, clock and routing rows start afresh.
            require(slot->restart_empty(now,roads,place.count()),"invalid borrowed local arena");
            auto service=std::move(*slot);
            slot.reset();
            if (stats) ++stats->reused;
            return service;
        }
        return LocalTransit(nodes,place.roads(),place.count(),place.table());
    }
    void put(LocalTransit& service,bool gated,BlockTime* stats) {
        require(!service.counts().total(),"retiring occupied local network");
        for (auto& slot:bins(gated)) if (!slot) {
            if (service.payload_bytes()>max_payload) return;
            slot.emplace(std::move(service));
            if (stats) ++stats->parked;
            return;
        }
    }
    U64 retained() const noexcept {
        U64 bytes=0;
        for (const auto& slot:idle) if (slot) bytes+=slot->payload_bytes();
        return bytes;
    }
};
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
    LocalFlow(const Address& place,Tick now,FlowCache& cache,BlockTime* stats)
        :solver(cache.take(place,now,stats)) {}
    void retire(FlowCache& cache,bool gated,BlockTime* stats) {
        cache.put(std::get<LocalTransit>(solver),gated,stats);
    }
    void two_queues(bool enabled) {
        if (auto* compact=std::get_if<LocalTransit>(&solver)) compact->prefer_two_queues(enabled);
    }
    void active_mask(bool enabled,bool arrivals) {
        if (auto* compact=std::get_if<LocalTransit>(&solver)) {
            static_cast<void>(compact->prefer_active_mask(enabled));
            static_cast<void>(compact->prefer_arrival_mask(arrivals));
        }
    }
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
    void enter(Tick now,bool compact,FlowCache* cache=nullptr,BlockTime* stats=nullptr) {
        if (cache) flow.emplace(place,now,*cache,stats);
        else flow.emplace(place,compact);
        require(flow->skip_to(now),"cannot start local network");
    }
    // A dense reference keeps all networks alive and calls step every
    // tick. Sleeping networks can go away completely after the last trip.
    Work step(Histories::Writer records,Tick now,bool dense,bool compact=true,proof::Wake* log=nullptr,
               BlockTime* stats=nullptr,FlowCache* cache=nullptr,bool pair=false,Planning plans={}) {
        const auto wave=place.ordinal(now),begin=place.begins(wave);
        if (!flow) {
            require(now==begin || dense,"woke a town too late");
            if (stats) {
                Stopwatch clock;
                enter(now,compact,cache,stats);
                stats->enter+=clock.ms();
                ++stats->created;
            } else enter(now,compact,cache);
            flow->two_queues(pair);
            flow->active_mask(plans.mask,plans.arrivals);
            if (plans.trips) *plans.trips=std::make_unique<Choice[]>(place.count());
        }
        if (log) {
            log->reset();
            log->place=place.district;
        }
        auto result=flow->run([&](auto& transit){return advance(transit,records,now,dense,wave,begin,log,plans);});
        if (!dense && result.next==place.begins(wave+1)) {
            const auto retire=[&] {
                if (cache) flow->retire(*cache,place.gated(),stats);
                if (plans.trips) plans.trips->reset();
                flow.reset();
            };
            if (stats) {
                Stopwatch clock;
                retire();
                stats->retire+=clock.ms();
                ++stats->dropped;
            } else retire();
        }
        return result;
    }
    template<class Solver>
    Work advance(Solver& transit,Histories::Writer records,Tick now,bool dense,Tick wave,Tick begin,
                  proof::Wake* log,Planning plans) {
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
                const auto p=plans.get(place,id,m,wave);
                require(transit.submit(p.trip),"invalid village trip");
                if (plans.trips) (*plans.trips)[id].remember(p);
                if (log) log->requests.push_back(p.trip);
            }
            delta.sent=part.size();
        }
        const auto arrivals=[&] {
            if (!log) return transit.step();
            if constexpr (std::is_same_v<Solver,Transit>)
                return transit.step(UINT32_MAX,&log->admissions);
            else return transit.step(&log->admissions);
        }();
        if (log) log->arrivals.assign(arrivals.begin(),arrivals.end());
        auto* updated=arrivals.empty()?nullptr:records.edit().data();
        for (const auto& a:arrivals) {
            const auto id=static_cast<U32>(a.id);
            auto& word=updated[id];
            auto m=Memory::from(word);
            require(a.finish==now && a.start==place.departs(id,wave) && m.count==wave &&
                    now-begin<limit && a.hops>=2 && a.waited<now-a.start,"invalid village arrival");
            const auto [line,changed]=plans.receipt(place,id,m,wave);
            word=Memory{m.count+1,static_cast<U32>(a.waited),line,
                m.changes+static_cast<U32>(changed),static_cast<U32>(now+1)}.bits();
            ++delta.arrived;
            delta.wait+=a.waited;
            delta.travel+=now-a.start;
            delta.hops+=a.hops;
            delta.changes+=changed;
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
// Optional observation receipt. Neither the deferred aggregate nor a
// later snapshot may stand in for an intermediate traffic boundary.
struct LocalReceipt {Totals totals; Load load;};
class Settlements {
    DistrictBands bands_;
    bool dense_,compact_;
    std::vector<Town> towns_;
    std::unique_ptr<FlowCache[]> cache_;
    bool pair_{},mask_{},arrivals_{};
    std::vector<Traits> traits_;
    std::vector<U32> offsets_;
    std::vector<Decisions> decisions_;
    Planning planning(U32 index) {
        return {traits_.empty()?nullptr:traits_.data()+offsets_[index],
                decisions_.empty()?nullptr:&decisions_[index],mask_,arrivals_};
    }
    Histories records_;
    std::vector<Histories::Writer> writers_;
    Calendar clock_;
    std::optional<WakeWheel> wheel_;
    std::vector<Event> events_;
    std::vector<Work> results_;
    bool align_results_{};
    std::span<Work> result_rows(U32 n) {
        // Within eight contiguous 72-byte records, exactly one begins on
        // a 64-byte boundary. No per-record padding or pointer cast needed.
        static_assert(sizeof(Work)==72 && alignof(Work)==8);
        results_.resize(n+(align_results_?7:0));
        std::size_t skip=0;
        if (align_results_ && n) {
            const auto base=reinterpret_cast<std::uintptr_t>(results_.data());
            skip=(8-(base/8)%8)%8;
        }
        return std::span{results_}.subspan(skip,n);
    }
    std::vector<Load> loads_;
    struct Delta {U32 queued{},moving{},sent{},arrived{};};
    struct alignas(64) Reduction {Totals total{};U64 visits{};};
    std::vector<Reduction> reductions_;
    std::vector<Delta> deltas_,totals_by_tick_;
    U64 signature_=0,agents_=0;
    Totals totals_;
    Load active_;
    U64 visited_{},peak_{},peak_waiting_{};
    U32 grain_=12;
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
    Tick now() const noexcept { return wheel_?wheel_->now():clock_.now(); }
    void align_results(bool enabled) noexcept {align_results_=enabled;}
    // Offline line replay of the scalar history accesses and output buffers
    // for the most recent step. Never part of a throughput trial.
    template<class Model> void trace_arrays(Model& model,std::span<const proof::Wake> wakes) {
        const auto output=result_rows(static_cast<U32>(wakes.size()));
        for (U32 k=0;k<wakes.size();++k) {
            const auto& events=wakes[k];
            const auto& rows=records_.at(events.place-first());
            for (const auto& r:events.requests) model.touch(&rows.at(r.id),sizeof(U64));
            for (const auto& a:events.arrivals) {
                model.touch(&rows.at(a.id),sizeof(U64));
                model.touch(&rows.at(a.id),sizeof(U64));
            }
            model.touch(&output[k],sizeof(Work));
        }
        for (const auto& row:output) model.touch(&row,sizeof(Work));
    }
    void reuse_networks(bool enabled) {
        if (enabled && compact_) {
            if (!cache_) cache_=std::make_unique<FlowCache[]>(FlowCache::blocks);
        } else cache_.reset();
    }
    void two_queues(bool enabled) {
        pair_=enabled && compact_;
        for (auto& town:towns_) if (town.flow) town.flow->two_queues(pair_);
    }
    void active_mask(bool enabled,bool arrivals=false) {
        mask_=enabled && compact_;
        arrivals_=arrivals && compact_;
        for (auto& town:towns_) if (town.flow) town.flow->active_mask(mask_,arrivals_);
    }
    // This fixture binds every commuting slot to generation 1 for its
    // lifetime. A different seed, ruleset or identity table must rebuild,
    // never import another world's cache. Activation is barrier-only.
    void plan_method(PlanMethod method) {
        std::vector<Traits> traits;
        std::vector<U32> offsets;
        std::vector<Decisions> decisions;
        if (method==PlanMethod::attributes) {
            traits.reserve(agents_);
            offsets.reserve(towns_.size());
            for (const auto& town:towns_) {
                offsets.push_back(static_cast<U32>(traits.size()));
                const auto& ids=town.place.agents;
                for (auto i=ids.begin;i<ids.end;++i) traits.push_back(Traits::make(i));
            }
            require(traits.size()==agents_,"incorrect trait count");
        } else if (method==PlanMethod::departures) {
            decisions.resize(towns_.size());
            std::vector<Journey> live;
            for (U32 i=0;i<towns_.size();++i) {
                const auto& town=towns_[i];
                if (!town.flow) continue;
                const auto at=town.place;
                decisions[i]=std::make_unique<Choice[]>(at.count());
                town.flow->copy_journeys(live);
                for (const auto& journey:live) {
                    const auto id=static_cast<U32>(journey.request.id);
                    const auto m=Memory::from(records_[i][id]);
                    const auto p=plan(at,id,m,at.ordinal(journey.start));
                    require(p.trip==journey.request,"stale departure decision");
                    decisions[i][id].remember(p);
                }
            }
        }
        traits_.swap(traits);
        offsets_.swap(offsets);
        decisions_.swap(decisions);
    }
    U64 choice_bytes() const noexcept {
        U64 bytes=traits_.capacity()*sizeof(Traits)+offsets_.capacity()*sizeof(U32)
                 +decisions_.capacity()*sizeof(Decisions);
        for (U32 i=0;i<decisions_.size();++i)
            if (decisions_[i]) bytes+=towns_[i].place.count()*sizeof(Choice);
        return bytes;
    }
    U64 cached_payload() const noexcept {
        U64 bytes=0;
        if (cache_) for (U32 i=0;i<FlowCache::blocks;++i) bytes+=cache_[i].retained();
        return bytes;
    }
    // A barrier-only choice. The calendar is derived from the same wake
    // times on initialization and on load. Neither representation is saved.
    void wake_wheel(bool enabled) {
        if (enabled==wheel_.has_value()) return;
        if (enabled) {
            require(!dense_,"dense reference uses the general calendar");
            WakeWheel fast(now(),static_cast<U32>(towns_.size()));
            for (const auto& e:clock_.snapshot()) {
                require(!e.phase && !e.sequence && !e.payload && fast.push(e.source,e.tick),
                        "ineligible local reservation");
            }
            require(fast.size()==towns_.size(),"missing local reservation");
            clock_=Calendar(now(),1);
            wheel_.emplace(std::move(fast));
        } else {
            Calendar slow(now(),half+1);
            wheel_->each([&](U32 id,Tick at) {
                require(slow.push({at,0,id,0,0}),"invalid calendar handoff");
            });
            require(slow.size()==towns_.size(),"missing wake on handoff");
            clock_=std::move(slow);
            wheel_.reset();
        }
    }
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
    void grain(U32 value) {
        require(value && value<=65'536,"invalid settlement grain");
        grain_=value;
    }
    void step(Executor& pool,std::vector<proof::Wake>* log=nullptr,bool delay=false,TownProfile* profile=nullptr) {
        std::optional<Stopwatch> watch;
        if (profile) watch.emplace();
        const auto tick=now();
        require(tick<Tick{half}*shift_count,"invalid local clock");
        std::span<const U32> due;
        if (wheel_) due=wheel_->due();
        else require(clock_.pop(events_),"invalid local calendar");
        const auto n=static_cast<U32>(wheel_?due.size():events_.size());
        const auto source=[&](U32 k) {return wheel_?due[k]:events_[k].source;};
        const auto popped=profile?watch->ms():0.;
        if (profile) {
            profile->pop+=popped;
            profile->sorted+=wheel_?wheel_->reordered():clock_.last_sort().reordered;
            profile->buffer_growth+=(n+(align_results_?7:0)>results_.capacity())+(n>writers_.capacity());
            profile->blocks.resize((n+grain_-1)/grain_);
        }
        if (log) log->resize(n);
        const auto output=result_rows(n);
        // One wake per town. Detach only the touched directories here.
        // A town forks its own history only upon an actual arrival.
        writers_.reserve(n);
        const auto allocated=profile?watch->ms():0.;
        for (U32 k=0;k<n;++k) writers_.push_back(records_.prepare(source(k)));
        const auto detached=profile?watch->ms():0.;
        const auto caller=profile?std::this_thread::get_id():std::thread::id{};
        pool.run(n,grain_,[&](U32 block,Range r) {
            auto* stats=profile?&profile->blocks[block]:nullptr;
            if (stats) {
                *stats={};
                stats->at=watch->ms();
                stats->worker=std::this_thread::get_id();
                stats->caller=stats->worker==caller;
            }
            if (delay) proof::perturb(tick,block);
            auto* cache=cache_ && block<FlowCache::blocks?&cache_[block]:nullptr;
            for (U32 k=r.begin;k<r.end;++k) {
                const auto index=source(k);
                output[k]=towns_[index].step(writers_[k],tick,dense_,compact_,
                    log?&(*log)[k]:nullptr,stats,cache,pair_,planning(index));
            }
            if (stats) stats->until=watch->ms();
        });
        const auto dispatched=profile?watch->ms():0.;
        writers_.clear();
        for (U32 k=0;k<n;++k) {
            auto id=source(k);
            const auto& r=output[k];
            auto& old=loads_[id];
            require(old.total()+r.delta.sent==r.delta.arrived+r.queued+r.moving,
                "local queue and traffic counts do not balance");
            active_.queued=active_.queued-old.queued+r.queued;
            active_.moving=active_.moving-old.moving+r.moving;
            old={r.queued,r.moving};
            totals_+=r.delta;
            if (!profile && !wheel_) book(id,r.next);
        }
        const auto merged=profile?watch->ms():0.;
        if (wheel_) require(wheel_->renew(output),"invalid local reschedule");
        if (profile) {
            // Split the same ordered loop to isolate rebooking for the
            // profiler. The uninstrumented path above stays fused.
            if (!wheel_) for (U32 k=0;k<n;++k) book(events_[k].source,output[k].next);
            const auto booked=watch->ms();
            profile->buffers+=allocated-popped;
            profile->detach+=detached-allocated;
            profile->merge+=merged-dispatched;
            profile->book+=booked-merged;
            profile->collect(detached,dispatched,pool.lanes(),output.data(),grain_*sizeof(Work));
        }
        require(totals_.sent==totals_.arrived+active_.total() &&
            (wheel_?wheel_->size():clock_.size())==towns_.size(),"village activity balance");
        visited_+=n;
        peak_=std::max<U64>(peak_,active_.total());
        peak_waiting_=std::max<U64>(peak_waiting_,active_.queued);
    }
    // Fixed owners do not communicate between towns. Keep each town on
    // one worker for its whole interval. Chronological rebooking, route
    // edits, service slots, retries and history writes still go through
    // Town::step. Reduce signed changes in unsigned arithmetic modulo 2^32.
    // Every true aggregate is bounded by the population (<=30,000,000).
    bool supports_window() const noexcept {return wheel_.has_value() && !dense_;}
    struct SpanStats { U64 owners{},wakes{},blocks{}; };
    SpanStats window(Executor& pool,Tick end,std::span<proof::StepLog> log={},
                     std::span<LocalReceipt> receipts={}) {
        const auto begin=now();
        require(supports_window() && end>begin && end-begin<=half && end<=Tick{half}*shift_count &&
                (log.empty() || log.size()==end-begin) && (receipts.empty() || receipts.size()==end-begin),
                "invalid local window");
        const auto width=static_cast<U32>(end-begin);
        const auto due=wheel_->due_until(end);
        const auto n=static_cast<U32>(due.size());
        const auto blocks=(n+grain_-1)/grain_;
        const auto pitch=(width+3)&~3u;
        const auto output=result_rows(n);
        reductions_.resize(blocks);
        deltas_.resize(std::size_t{blocks}*pitch);
        std::vector<Totals> details(receipts.empty()?0:std::size_t{blocks}*pitch);
        struct Recorded {U32 i;proof::Wake wake;};
        std::vector<std::vector<Recorded>> records(log.empty()?0u:blocks);
        for (auto& step:log) step.wakes.clear();
        writers_.reserve(n);
        for (const auto item:due) writers_.push_back(records_.prepare(item.id));
        pool.run(n,grain_,[&](U32 block,Range range) {
            auto& sum=reductions_[block];
            sum={};
            auto* delta=deltas_.data()+std::size_t{block}*pitch;
            std::fill_n(delta,width,Delta{});
            auto* cache=cache_ && block<FlowCache::blocks?&cache_[block]:nullptr;
            if (!log.empty() && log.front().delay) proof::perturb(begin,block);
            for (U32 k=range.begin;k<range.end;++k) {
                const auto id=due[k].id;
                auto& town=towns_[id];
                auto old=loads_[id];
                auto t=due[k].at;
                const auto plan=planning(id);
                do {
                    const auto index=static_cast<U32>(t-begin);
                    auto* trace=log.empty()?nullptr:&records[block].emplace_back(Recorded{index,{}}).wake;
                    const auto r=town.step(writers_[k],t,false,compact_,trace,nullptr,cache,pair_,plan);
                    require(r.next>t && r.next-t<=half &&
                            old.total()+r.delta.sent==r.delta.arrived+r.queued+r.moving,
                            "invalid window renewal or population imbalance");
                    auto& d=delta[index];
                    d.queued+=r.queued-old.queued;
                    d.moving+=r.moving-old.moving;
                    d.sent+=static_cast<U32>(r.delta.sent);
                    d.arrived+=static_cast<U32>(r.delta.arrived);
                    old={r.queued,r.moving};
                    sum.total+=r.delta;
                    if (!receipts.empty()) details[std::size_t{block}*pitch+index]+=r.delta;
                    ++sum.visits;
                    t=r.next;
                } while (t<end);
                loads_[id]=old;
                output[k].next=t;
            }
        });
        writers_.clear();
        require(wheel_->renew_until(end,output),"invalid window commit");
        if (!log.empty()) {
            for (auto& block:records) for (auto& event:block)
                log[event.i].wakes.push_back(std::move(event.wake));
            for (auto& step:log) std::sort(step.wakes.begin(),step.wakes.end(),
                [](const auto& a,const auto& b){return a.place<b.place;});
        }
        const auto before=visited_;
        U64 outstanding=active_.total();
        auto prefix=totals_;
        std::fill(receipts.begin(),receipts.end(),LocalReceipt{});
        totals_by_tick_.assign(width,{});
        for (U32 k=0;k<blocks;++k) {
            const auto& block=reductions_[k];
            visited_+=block.visits;
            totals_+=block.total;
            const auto* delta=deltas_.data()+std::size_t{k}*pitch;
            for (U32 i=0;i<width;++i) {
                auto& row=totals_by_tick_[i];
                row.queued+=delta[i].queued;
                row.moving+=delta[i].moving;
                row.sent+=delta[i].sent;
                row.arrived+=delta[i].arrived;
                if (!receipts.empty()) receipts[i].totals+=details[std::size_t{k}*pitch+i];
            }
        }
        U32 position=0;
        for (const auto& row:totals_by_tick_) {
            active_.queued+=row.queued;
            active_.moving+=row.moving;
            outstanding+=row.sent;
            require(outstanding>=row.arrived && active_.queued<=agents_ && active_.moving<=agents_ &&
                    outstanding-row.arrived==active_.total(),"invalid intermediate town balance");
            outstanding-=row.arrived;
            if (!receipts.empty()) {
                prefix+=receipts[position].totals;
                receipts[position++]={prefix,active_};
            }
            peak_=std::max<U64>(peak_,active_.total());
            peak_waiting_=std::max<U64>(peak_waiting_,active_.queued);
        }
        require(receipts.empty() || (prefix==totals_ && position==receipts.size()),"incomplete local receipts");
        require(totals_.sent==totals_.arrived+active_.total() && wheel_->size()==towns_.size(),
                "invalid town boundary");
        return {n,visited_-before,blocks};
    }
    U64 admissions() const {
        // Completed histories exclude trips on the road across midnight.
        auto result=totals_.hops;
        std::vector<Journey> live;
        for (const auto& town:towns_) if (town.flow) {
            live.clear();
            town.flow->copy_journeys(live);
            for (const auto& trip:live) result+=trip.hops;
        }
        return result;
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
                require(m.count==wave+(id<started && !away) && m.arrival<=now() && m.bits()==word &&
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
            <<" memory_bytes="<<agents_*sizeof(U64)<<" idle_payload_bytes="<<cached_payload()
            <<" choice_bytes="<<choice_bytes()<<'\n';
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
            w.begin({tag,tick>legacy_until?2u:1u,80+count*4ULL+agents*8+head.back()*36});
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
                // A wave never leaves this 32-bit absolute subdomain.
                // LocalTransit may internally rebase at an empty clock.
                require(j.ready<=UINT32_MAX && j.entered<=UINT32_MAX && j.due<=UINT32_MAX &&
                        j.waited<=UINT32_MAX && j.hops<=UINT32_MAX,"local time does not fit archive");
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
    static std::unique_ptr<Settlements> read(ArchiveReader& r,U32 tag,DistrictBands layout,
                                             bool compact=true) {
        const auto tick=r.info().tick;
        require(tick<=Tick{half}*shift_count,"local time outside test horizon");
        static_cast<void>(r.expect(tag,tick>legacy_until?2u:1u));
        std::array<U64,10> head;
        r.array<U64>(head);
        auto out=std::make_unique<Settlements>(layout,false,compact);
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
                        item.line<side && item.wait<limit && item.arrival<=tick && item.bits()==word,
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
