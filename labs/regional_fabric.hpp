#pragma once
// Synthetic regional workload shared by the standalone differential test
// and the combined simulation. No region, calendar or journey semantics
// from this fixture enter the SDK.
#include "population.hpp"
#include "bands.hpp"
#include "crossing.hpp"
#include "bridge_plan.hpp"
#include "world_links.hpp"
#include <meridian/codec.hpp>
#include <meridian/accrual.hpp>
#include <array>
#include <numeric>

namespace lab::regions {
constexpr U32 period=Population::period;
constexpr U32 hubs=256, width=16, batch=16, party_size=16, fleets=1024;
constexpr U32 closure=2800,opening=4200,restart=2940;
constexpr U64 credit=1'000'000;
constexpr U32 travel_units=3;
constexpr U32 no_rate=UINT32_MAX;
inline U32 weight(GroupId g) { return 1+g%31; }
inline std::vector<Link> layout() {
    std::vector<Link> result;
    auto pair=[&](U32 a,U32 b,Passage p) {
        result.push_back({a,b,p}); result.push_back({b,a,p});
    };
    pair(135,136,{2,3});
    pair(71,72,{3,4});
    pair(199,200,{5,2});
    for (U32 i=0;i<hubs;++i) {
        if (i%width!=width-1 && i%width!=7) pair(i,i+1,{2,4});
        if (i+width<hubs) pair(i,i+width,{1,4});
    }
    return result;
}
struct Record {
    U32 group,at=0;
    U64 score=0;
};
static_assert(BridgePlan::end_tick<=UINT32_MAX);
static_assert(BridgePlan::end_tick*31>UINT32_MAX); // cumulative personal credit needs 64 bits

// Projection data only. Journeys own passengers until a physical arrival.
// Only a geographical profile has the geometry for a physical trace.
struct Flow {
    TicketId id;
    U32 from,to,passengers;
    Tick departure;
    NodeId node;
    LinkId link;
    Tick entered,due;
    Stage stage;
    Range history;
};
struct Census {
    Tick tick{};
    U64 population{},in_transit{},delivered{},departures{};
    std::vector<U64> residents;
    std::vector<Flow> journeys;
    std::vector<LinkId> traversed;
    std::shared_ptr<const geo::Atlas> geography;
};
class Fabric {
    U32 rows,regions,large;
    bool commuters;
    DistrictBands bands;
    std::vector<Range> anchors;
    Accrual accrual;
    std::unique_ptr<MembershipScratch> scratch;
    const Membership& index=accrual.membership();
    std::vector<Increment> credits;
    bool eager=false;
    Cadence cadence;
    Ledger book;
    std::shared_ptr<const geo::Atlas> geography;
    Transit route;
    std::vector<Admission> admitted;
    std::vector<std::vector<LinkId>> history;
    NodeId endpoint(U32 region) const noexcept { return geography?region:region%hubs; }
    Passage main_link(bool closed) const {
        auto p=geography?geography->links[0].passage:Passage{2,3};
        if (closed) p.capacity=0;
        return p;
    }
    std::vector<Record> oracle;
    std::vector<U64> exposure;
    std::vector<U64> occupancy,truth;
    std::vector<Move> moves;
    std::vector<Event> commands;
    std::vector<Instruction> ops;
    std::vector<Transfer> legs;
    std::vector<Boundary> changes;
    std::vector<U32> changed;
    std::vector<U32> mode;
    U64 departures{},landings{},transferred{},windows{},individual_updates{},peak_transit{},total_hops{};
    U64 allocated{};
    void interrupt(U32 g,U32 rate=0) {
        if (mode[g]==no_rate) changed.push_back(g);
        if (mode[g]==no_rate || rate) mode[g]=rate;
    }
    void move(U32 slot,U32 from,U32 to) {
        if (!oracle.empty()) require(oracle[slot].group==from,"unexpected origin");
        if (from<anchors.size()) {
            const auto r=anchors[from];
            require(slot<r.begin || slot>=r.end,"commuter migrated");
        }
        moves.push_back({{slot,1},from,to});
        interrupt(from);
        interrupt(to);
    }
    void push(Tick now,U32 phase,U32 source,Instruction op) {
        commands.push_back({now,phase,source,0,static_cast<U32>(ops.size())});
        ops.push_back(op);
    }
    void dispatch(Tick t,U32 day_tick,proof::Manifest* log) {
        // Leave enough time for even the longest path to drain before
        // the daily reference audit. This is a property of the workload.
        if (day_tick%8!=1 || day_tick>period-(geography?640u:128u)) return;
        commands.clear(); ops.clear(); legs.clear();
        for (U32 j=0;j<batch;++j) {
            const auto wave=t/8;
            const U32 vessel=regions+static_cast<U32>(allocated++%fleets);
            require(index.group(vessel).slots.empty(),"fleet still busy");
            auto src=large+static_cast<U32>((wave*batch+j)%(regions-large));
            if (!j && wave%20==0) src=static_cast<U32>(wave/20%large);
            const U64 key=draw(132,src,wave,j);
            auto dst=static_cast<U32>(key%regions);
            if (endpoint(dst)==endpoint(src)) dst=(dst+1)%regions;
            if (endpoint(dst)==endpoint(src)) dst=(dst+1)%regions;
            const auto slots=index.group(src).slots;
            // The same handles back regional residence and local journeys.
            // The commuting subset is anchored. Other cities' immigrants
            // can be sorted before or after that reserved interval.
            auto count=slots.size();
            auto first=count;
            const auto held=src<anchors.size()?anchors[src]:Range{};
            if (held.size()) {
                const auto lo=std::lower_bound(slots.begin(),slots.end(),held.begin);
                const auto hi=std::lower_bound(lo,slots.end(),held.end);
                require(hi-lo==held.size(),"lost commuter");
                first=static_cast<std::size_t>(lo-slots.begin());
                count-=held.size();
            }
            if (count<party_size) continue;
            const auto start=(key>>32)%count;
            for (U32 k=0;k<party_size;++k) {
                auto pos=(start+k)%count;
                if (pos>=first) pos+=held.size();
                move(slots[pos],src,vessel);
            }
            const auto i=static_cast<U32>(legs.size());
            legs.push_back({src,dst,party_size*travel_units});
            push(t,0,vessel,{Operation::reserve,0,{i,i+1}});
        }
        auto reserved=book.apply(commands,ops,legs);
        if (log) log->transfers=legs;
        commands.clear(); ops.clear();
        for (auto r:reserved) {
            require(r.accepted(),"unfunded manifest");
            auto line=legs[r.key.payload];
            const Request request{r.ticket,endpoint(line.from),endpoint(line.to)};
            require(route.submit(request),"invalid route");
            if (log) {
                log->receipts.push_back(r);
                log->requests.push_back(request);
            }
            push(t,1,r.key.source,{Operation::send,r.ticket});
            ++departures;
        }
        for (auto r:book.apply(commands,ops)) {
            require(r.accepted(),"failed departure");
            if (log) log->receipts.push_back(r);
        }
    }
    void unload(Tick t,proof::Manifest* log) {
        commands.clear(); ops.clear();
        const auto arrivals=route.step(UINT32_MAX,geography?&admitted:log?&log->admissions:nullptr);
        if (log) {
            if (geography) log->admissions=admitted;
            log->arrivals.assign(arrivals.begin(),arrivals.end());
        }
        for (const auto& a:admitted) {
            const auto* bill=book.find(a.id);
            require(bill && bill->sent,"admission without manifest");
            const auto vessel=bill->origin.source;
            auto& legs_taken=history.at(vessel-regions);
            const auto& edge=geography->links.at(a.link);
            const auto last=legs_taken.empty()?bill->legs.front().from:
                geography->links.at(legs_taken.back()).to;
            require(edge.from==last && a.entered+1==t && a.due-a.entered==edge.passage.ticks,
                "invalid physical admission");
            legs_taken.push_back(a.link);
        }
        for (auto a:arrivals) {
            const auto* bill=book.find(a.id);
            require(bill && bill->sent && bill->legs.size()==1,"missing manifest");
            const auto vessel=bill->origin.source;
            const auto destination=bill->legs[0].to;
            const auto group=index.group(vessel);
            require(group.units==party_size && a.start+1==bill->origin.tick &&
                a.finish+1==t,"invalid arrival");
            if (geography) {
                auto& path=history.at(vessel-regions);
                require(!path.empty() && path.size()==a.hops &&
                    geography->links.at(path.back()).to==destination,"wrong arrival point");
                path.clear();
            }
            for (auto i:group.slots) move(i,vessel,destination);
            push(t,2,vessel,{Operation::receive,a.id});
            ++landings;
            total_hops+=a.hops;
            transferred+=bill->legs[0].amount;
        }
        if (!commands.empty()) {
            for (auto r:book.apply(commands,ops)) {
                require(r.accepted(),"failed landing");
                if (log) log->receipts.push_back(r);
            }
        }
    }
    void integrate(Tick at,U32 t,Executor& pool,double* transfer_ms) {
        if (t==1) for (U32 g=0;g<large;++g) interrupt(g,1);
        if (t==2000 || t==4000) {
            interrupt(0,t==2000?period:1);
            interrupt(large,t==2000?1:period);
        }
        if (t==period) for (U32 g=0;g<index.groups();++g) interrupt(g);
        changes.clear();
        for (auto g:changed) {
            changes.push_back({g,mode[g],0});
            mode[g]=no_rate;
        }
        changed.clear();
        auto pending=cadence.close(at,changes);
        windows+=pending.size();
        credits.clear();
        for (auto w:pending) {
            const auto group=index.group(w.subject);
            occupancy[w.subject]+=(w.end-w.begin)*group.units;
            individual_updates+=group.slots.size();
            credits.push_back({w.subject,(w.end-w.begin)*weight(w.subject)});
        }
        // No two subjects can own the same slot at a boundary. Staged moves
        // become visible only after every old-owner range has settled.
        if (eager) pool.run(static_cast<U32>(pending.size()),128,[&](U32,Range range) {
            for (U32 i=range.begin;i<range.end;++i) {
                const auto w=pending[i];
                const auto score=(w.end-w.begin)*weight(w.subject);
                const auto slots=index.group(w.subject).slots;
                if (slots.empty()) continue;
                if (slots.back()-slots.front()+1==slots.size()) {
                    auto* first=exposure.data()+slots.front();
                    for (std::size_t j=0;j<slots.size();++j) first[j]+=score;
                } else {
                    for (auto slot:slots) exposure[slot]+=score;
                }
            }
        });
        std::optional<Stopwatch> cost;
        if (transfer_ms) cost.emplace();
        require(accrual.apply(credits,moves,scratch.get()),"invalid ownership transfer");
        if (transfer_ms) *transfer_ms=cost->ms();
        if (!oracle.empty()) for (auto& m:moves) {
            auto& rec=oracle[m.member.slot];
            require(rec.group==m.from,"duplicate move");
            truth[rec.group]+=at-rec.at;
            rec.score+=(at-rec.at)*weight(rec.group);
            rec.group=m.to;
            rec.at=static_cast<U32>(at);
        }
        const auto active=route.counts().total();
        peak_transit=std::max(peak_transit,active*U64{party_size});
        require(active==book.outstanding() && departures==landings+active &&
                index.units()==rows && index.size()==rows,"conservation error");
    }
    void verify_links() const {
        U64 at_sea=0;
        for (U32 i=regions;i<index.groups();++i) at_sea+=index.group(i).units;
        require(at_sea==book.outstanding()*party_size,"party ownership mismatch");
        U64 stock=0;
        for (U32 g=0;g<regions;++g) {
            const auto residents=U64{bands.first(g+1)-bands.first(g)};
            const auto actual=book.balance(g).account.stock;
            // Every passenger moves the same number of units. Even if
            // the entire initial population leaves, stock cannot run out.
            require(residents*travel_units<=credit &&
                    actual==credit-residents*travel_units+index.group(g).units*travel_units,
                    "migration and local balance disagree");
            stock+=actual;
        }
        require(stock+at_sea*travel_units==regions*credit && book.audit(),"inventory mismatch");
        if (geography) for (U32 i=0;i<fleets;++i)
            require(index.group(regions+i).units || history[i].empty(),"history without vessel");
        auto state=book.snapshot();
        require(state.next==departures+1,"wrong manifest sequence");
        for (auto& b:state.open) {
            require(b.legs.size()==1 && b.legs.front().amount==party_size*travel_units &&
                b.origin.source>=regions && b.origin.source<regions+fleets,"bad regional transfer");
            const auto* j=route.find(b.id);
            require(j && b.sent && j->request.units==1 && j->request.access==UINT32_MAX &&
                !j->request.priority && j->start+1==b.origin.tick &&
                j->request.origin==endpoint(b.legs[0].from) &&
                index.group(b.origin.source).units==party_size &&
                endpoint(b.legs[0].to)==j->request.destination,"orphan manifest");
            if (!geography) continue;
            auto& path=history.at(b.origin.source-regions);
            require(path.size()==j->hops && path.size()<=period,"wrong trace length");
            auto node=j->request.origin;
            U64 duration=0;
            for (auto id:path) {
                const auto& e=geography->links.at(id);
                require(e.from==node && node!=j->request.destination,"disconnected trip trace");
                node=e.to;
                duration+=e.passage.ticks;
            }
            if (j->stage==Stage::moving) {
                require(!path.empty() && path.back()==j->link &&
                    j->due-j->entered==geography->links[j->link].passage.ticks &&
                    j->due-j->start-j->waited==duration,"wrong underway time");
            } else require(node==j->node && j->ready-j->start-j->waited==duration,
                "wrong landing time");
        }
    }

    void prepare() {
        require(route.prepare_routes(UINT32_MAX,std::array<LinkId,2>{0,1}),"route index failed");
    }
    void validate(const Population& people,Tick t) const {
        const auto limit=period-(geography?640u:128u);
        const auto waves=(t/period)*((limit+7)/8)+(std::min<Tick>(t%period,limit)+7)/8;
        require(index.extent()==rows && index.size()==rows && index.units()==rows &&
                index.groups()==regions+fleets && index.audit() &&
                route.now()==t && cadence.now()==t && book.accounts()==regions &&
                allocated==waves*batch && departures<=allocated && landings<=departures &&
                departures==landings+route.counts().total() && total_hops<=landings*period &&
                windows<=t*index.groups() && individual_updates<=t*rows &&
                peak_transit<=fleets*party_size && peak_transit>=route.counts().total()*party_size &&
                transferred==landings*party_size*travel_units,"invalid regional state");
        U64 area=0,expected=0,actual=0;
        for (U32 g=0;g<index.groups();++g) {
            auto bucket=index.group(g);
            const auto slot=cadence.slot(g);
            require(bucket.slots.size()==bucket.units &&
                (slot.period==1 || slot.period==period),"invalid settlement state");
            const auto open=(t-slot.since)*bucket.units;
            require(open<=t*rows-area && occupancy[g]<=t*rows-area-open,"bad person-time");
            area+=occupancy[g]+open;
            expected+=occupancy[g]*weight(g);
        }
        for (U32 i=0;i<rows;++i) {
            const auto h=people.rows.handle_at(i);
            const auto a=index.at(i);
            require(h.generation==1 && a.generation==1 && a.units==1 &&
                a.group<index.groups(),"regional identity mismatch");
            if (commuters && i<large*Crossing::roster && i%Crossing::roster<Crossing::requests)
                require(a.group==i/Crossing::roster,"absent commuter");
            const auto value=accrual.value(h);
            require(value<=t*31,"bad personal credit");
            actual+=value;
        }
        check_anchors();
        require(area==t*rows && actual==expected,"regional integration mismatch");
        verify_links();
    }
    void check_anchors() const {
        for (U32 g=0;g<anchors.size();++g) {
            const auto held=anchors[g];
            const auto slots=index.group(g).slots;
            const auto first=std::lower_bound(slots.begin(),slots.end(),held.begin);
            require(std::lower_bound(first,slots.end(),held.end)-first==held.size(),
                "commuter assigned to another place");
        }
    }
public:
    Fabric(U32 count,U32 detailed,bool fixed,bool physical=false,bool villages=false,
           DistrictBands::Offsets offsets={})
        : rows(count),regions(count/1000),large(detailed),commuters(fixed),
          bands{rows,regions,large,40,0,std::move(offsets)},
          cadence(regions+fleets,period),book(std::vector<Account>(regions,{1,credit})),
          geography(physical?geo::atlas():nullptr),
          route(physical?regions:hubs,physical?geography->links:layout(),8),history(physical?fleets:0),
          occupancy(regions+fleets),mode(regions+fleets,no_rate) {
        require(!physical || regions==geo::count,"mixed travel requires all districts");
        require(large && large<=16 && count>=600'000 && count<=30'000'000 &&
                count>=large*Crossing::roster+100'000,"too few remote residents");
        require(!villages || fixed,"incompatible shift policy");
        require(bands.valid_offsets() && (!bands.offsets || villages),"invalid regional boundaries");
        if (fixed) {
            const auto n=villages?regions:large;
            anchors.reserve(n);
            for (U32 i=0;i<n;++i) anchors.push_back(bands.workers(i));
        }
    }
    Fabric(const Fabric&)=delete;
    Fabric& operator=(const Fabric&)=delete;
    void initialize(const Population& people,bool reference=false,bool direct=false) {
        prepare();
        MembershipState initial{regions+fleets,{}};
        initial.slots.reserve(rows);
        if (reference) {
            oracle.reserve(rows);
            truth.resize(regions+fleets);
        }
        eager=direct;
        if (eager) exposure.resize(rows);
        require(people.rows.size()==rows && people.rows.extent()==rows,"invalid population");
        for (U32 g=0;g<regions;++g) {
            const auto end=bands.first(g+1);
            for (U32 i=bands.first(g);i<end;++i) {
                const auto id=people.rows.handle_at(i);
                require(id.generation==1,"invalid handle generation");
                initial.slots.push_back({id.generation,g,1});
                if (reference) oracle.push_back({g});
            }
        }
        accrual=Accrual(std::move(initial));
    }
    U32 districts() const noexcept { return regions; }
    bool physical() const noexcept { return !!geography; }
    U64 fingerprint() const noexcept { return geography?geography->signature:0; }
    U64 active() const noexcept { return book.outstanding(); }
    void describe(Census& out) const {
        out.tick=cadence.now();
        out.geography=geography;
        out.population=rows;
        out.delivered=transferred;
        out.departures=departures;
        out.residents.resize(regions);
        out.journeys.clear();
        out.traversed.clear();
        U64 total=0;
        for (U32 g=0;g<regions;++g) {
            out.residents[g]=index.group(g).units;
            total+=out.residents[g];
        }
        out.in_transit=0;
        std::vector<Journey> active_trips;
        route.copy_journeys(active_trips);
        for (const auto& j:active_trips) {
            const auto* bill=book.find(j.request.id);
            require(bill && bill->sent && bill->legs.size()==1,"orphan live transfer");
            const auto& line=bill->legs.front();
            const auto members=index.group(bill->origin.source).units;
            require(members==party_size && line.from<regions && line.to<regions,
                "invalid live transfer");
            out.in_transit+=members;
            const auto first=static_cast<U32>(out.traversed.size());
            if (geography) {
                const auto& path=history.at(bill->origin.source-regions);
                out.traversed.insert(out.traversed.end(),path.begin(),path.end());
            }
            out.journeys.push_back({bill->id,line.from,line.to,
                static_cast<U32>(members),bill->origin.tick,j.node,j.link,j.entered,j.due,j.stage,
                {first,static_cast<U32>(out.traversed.size())}});
        }
        require(total+out.in_transit==rows && book.outstanding()==out.journeys.size(),
                "published regional membership divergence");
    }
    U64 signature() const noexcept {
        return mix64(departures+mix64(landings+mix64(total_hops+mix64(windows))));
    }
    void verify_departures(const Population& people,U32 city,U32 first,U32 last) const {
        require(city<large && first<=last && last<=Crossing::requests,"bad local departure");
        for (U32 i=first;i<last;++i) {
            auto h=people.rows.handle_at(city*Crossing::roster+i);
            require(h.generation==1 && index.owner(h)==city,"traveller not resident");
        }
    }
    // Keep the exact shortcut index as the fallback on a small memory
    // budget. The two frequently edited edges remain in its live overlay.
    bool prepare_hubs() {return route.prepare_hubs(128ull<<20);}
    void reuse_transfers(bool enable,bool grouped=false) {
        if (enable) scratch=std::make_unique<MembershipScratch>(grouped?index.groups():0);
        if (!enable) scratch.reset();
    }
    U64 indexed_transfers() const {return scratch?scratch->indexed_batches():0;}
    auto route_stats() const {return route.network().stats();}
    bool anchored() const noexcept {return commuters && anchors.size()==regions;}
    U64 unloaded() const noexcept {return landings;}
    U64 delivered_hops() const noexcept {return total_hops;}
    // Observation only. Do not infer idleness from a lack of admissions.
    [[nodiscard]] bool busy_route() const noexcept {return route.counts().total()!=0;}
    struct Timing { double departure{},traffic{},integral{},ownership{}; };
    bool step(Tick at,Executor& pool,proof::StepLog* log=nullptr,Timing* split=nullptr) {
        require(at<=BridgePlan::end_tick && route.now()+1==at && cadence.now()+1==at,"regional time mismatch");
        std::optional<Stopwatch> profile;
        if (split) profile.emplace();
        const auto t=1+static_cast<U32>((at-1)%period);
        moves.clear();
        if (t==closure || t==opening) {
            const auto p=main_link(t==closure);
            route.change(0,p); route.change(1,p);
        }
        auto* transport=log?&log->region:nullptr;
        if (transport) transport->reset();
        dispatch(at,t,transport);
        if (split) split->departure=profile->ms();
        unload(at,transport);
        if (split) split->traffic=profile->ms()-split->departure;
        integrate(at,t,pool,split?&split->ownership:nullptr);
        if (split) split->integral=profile->ms()-split->traffic-split->departure;
        if (log) {
            log->moves=moves;
            log->credits=credits;
        }
        return !moves.empty();
    }

    struct Frozen {
        Accrual::Frozen state;
        CadenceState clock;
        Ledger::Frozen stock;
        Transit::Frozen transport;
        std::vector<U64> area;
        std::array<U64,8> stats;
        std::vector<U32> traces;
        void write(ArchiveWriter& out,U32& tag) const {
            state.write(out,tag++);
            write_cadence(out,tag++,clock);
            write_ledger(out,tag++,stock.snapshot());
            write_transit(out,tag++,transport.snapshot());
            out.begin({tag++,1,8ULL*(stats.size()+area.size())});
            out.array<U64>(stats);
            out.array<U64>(area);
            out.end();
            if (!traces.empty()) {
                out.begin({tag++,1,4ULL*traces.size()});
                out.array<U32>(traces);
                out.end();
            }
        }
    };
    Frozen freeze() const {
        Frozen image{accrual.freeze(),cadence.snapshot(),book.freeze(),route.freeze(),occupancy,
            {departures,landings,transferred,windows,individual_updates,peak_transit,total_hops,allocated},{}};
        if (geography) {
            image.traces.reserve(fleets+route.counts().total()*32);
            for (const auto& path:history) {
                image.traces.push_back(static_cast<U32>(path.size()));
                image.traces.insert(image.traces.end(),path.begin(),path.end());
            }
        }
        return image;
    }
    U64 detached_bytes(const Frozen& base) const noexcept {
        return accrual.detached_bytes(base.state);
    }
    // Only call while staging a new world. The caller checks the footer
    // before replacing the live world. Test-only oracle data is not encoded.
    void read(ArchiveReader& r,U32& tag,const Population& people) {
        const auto t=r.info().tick;
        require(t<=BridgePlan::end_tick,"unsupported time");
        accrual=Accrual::read(r,tag++,regions+fleets,rows);
        auto time=read_cadence(r,tag++,regions+fleets);
        require(time.slots.size()==regions+fleets && cadence.restore(std::move(time)),
                "bad regional clock");
        require(book.restore(read_ledger(r,tag++,{regions,fleets,fleets})),"bad regional stock");
        const U32 nodes=geography?regions:hubs;
        auto graph=geography?geography->links:layout();
        auto state=read_transit(r,tag++,{nodes,static_cast<U32>(graph.size()),fleets,0});
        if (t%period>=closure && t%period<opening)
            graph[0].passage.capacity=graph[1].passage.capacity=0;
        require(state.nodes==nodes && state.links==graph && route.restore(std::move(state)),
                "bad regional transport");
        std::array<U64,8> stats{};
        require(r.expect(tag++).bytes==8ULL*(stats.size()+occupancy.size()),"invalid regional stats");
        r.array<U64>(stats);
        r.array<U64>(occupancy);
        r.end();
        departures=stats[0]; landings=stats[1]; transferred=stats[2]; windows=stats[3];
        individual_updates=stats[4]; peak_transit=stats[5]; total_hops=stats[6]; allocated=stats[7];
        if (geography) {
            const auto size=r.expect(tag++).bytes;
            require(size%4==0 && size>=fleets*4ULL && size<=4ULL*fleets*(period+1),
                "invalid trace bytes");
            auto left=size/4;
            for (auto& path:history) {
                require(left,"missing vessel trace");
                const auto n=r.integer<U32>();
                require(n<=period && n<left,"oversize vessel trace");
                left-=1+n;
                path.resize(n);
                r.array<U32>(path);
            }
            require(left==0,"extra vessel traces");
            r.end();
        }
        validate(people,t);
        prepare();
    }
    void check() const { verify_links(); }
    U64 audit(const Population& people,U64 digest) const {
        verify_links();
        check_anchors();
        require(index.audit() && departures==landings && !book.outstanding(),"incomplete drain");
        const auto t=cadence.now();
        require(t%period==0,"invalid audit boundary");
        U64 actual=0,expected=0;
        auto projected=truth;
        for (U32 i=0;i<rows;++i) {
            const auto h=people.rows.handle_at(i);
            const auto g=index.owner(h);
            require(g<regions && h.generation==1,"missing resident");
            const auto score=accrual.value(h);
            actual+=score;
            if (!oracle.empty()) {
                const auto& r=oracle[i];
                projected[r.group]+=t-r.at;
                require(g==r.group && score==r.score+(t-r.at)*weight(r.group),
                    "identity or residence time divergence");
            }
            if (eager) require(score==exposure[i],"eager credit divergence");
            digest+=mix64((U64{g}<<32)+i+mix64(score));
        }
        for (U32 g=0;g<index.groups();++g) expected+=occupancy[g]*weight(g);
        const U64 area=std::accumulate(occupancy.begin(),occupancy.end(),U64{});
        require((oracle.empty() || occupancy==projected) && area==U64{rows}*t &&
                expected==actual,"incorrect integrated totals");
        return digest;
    }
    void report() const {
        std::cout<<"regions="<<regions<<" geography="<<fingerprint()<<" anchored_commuters="<<(anchors.size()>large?rows*2/5:(commuters?large*Crossing::requests:0u))
                 <<" trips="<<departures<<" passenger_moves="<<departures*party_size
                 <<" peak_passengers_in_transit="<<peak_transit<<" units_delivered="<<transferred
                 <<" hops="<<total_hops<<" integrated_person_ticks="
                 <<std::accumulate(occupancy.begin(),occupancy.end(),U64{})<<" windows="<<windows
                 <<" equivalent_member_updates="<<individual_updates;
    }
};
} // namespace lab::regions
