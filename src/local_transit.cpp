#include <meridian/local_transit.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <functional>
#include <limits>
#include <stdexcept>

namespace meridian {
namespace {
using U8=std::uint8_t;
using U16=std::uint16_t;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U8 absent=UINT8_MAX;
constexpr U16 none=UINT16_MAX;
constexpr Tick last_clock=UINT64_MAX-UINT32_MAX+1;

// Positions in the small id arena double as the local trip ids. All times
// use the same epoch. No public state is ever persisted in this layout.
struct Slot {
    U32 start,ready,entered,waited,hops;
    U16 priority,next;
    U8 origin,destination,node,link,duration;
    Stage stage;
};
static_assert(sizeof(Slot)==32);
struct List {
    U16 head=none, count=0;
    void put(Slot* slots,U16 id) noexcept {
        slots[id].next=head;
        head=id;
        ++count;
    }
    template<class F> void drain(Slot* slots,F&& use) {
        auto id=head;
        head=none;
        count=0;
        while (id!=none) {
            const auto next=slots[id].next;
            use(id);
            id=next;
        }
    }
};

struct Gate {
    // Keep newcomers in intrusive lists. Only contended lanes need a
    // rank heap. A rank is exactly (priority:16, queue start:32, id:16).
    std::vector<U64> heap;
    List incoming;
    U8 service=absent,previous=absent;
    bool active=false;
    std::size_t size() const noexcept {return heap.size()+incoming.count;}
};
constexpr bool valid(Passage p) noexcept {
    return p.ticks && p.ticks<=LocalTransit::max_ticks && p.penalty<=UINT32_MAX-p.ticks;
}
bool supported(U32 n,const std::vector<Link>& edges,const Timetable& table) noexcept {
    if (!n || n>LocalTransit::max_nodes || edges.size()>LocalTransit::max_links ||
            table.routing!=ServiceRouting::fixed_cost || !table.valid(edges.size())) return false;
    for (const auto& e:edges) if (e.from>=n || e.to>=n || !valid(e.passage)) return false;
    return true;
}
template<class T> U64 bytes(const std::vector<T>& v) noexcept {
    return v.capacity()*sizeof(T);
}
} // namespace

struct LocalTransit::Impl {
    U32 nodes,ids,access;
    std::vector<Link> edges;
    Timetable timetable;
    Tick epoch=0,clock=0;
    std::unique_ptr<Slot[]> slots;
    std::vector<U64> live;
    std::vector<Gate> gates;
    std::vector<U8> active;
    std::vector<Arrival> arrivals;
    List pending,blocked;
    std::array<List,64> wheel;
    U64 occupied=0;
    U32 moving=0,total=0;

    // Reverse adjacency plus a lazy row of original first links per
    // destination. A mixed profile never enters this solver.
    std::vector<U8> incoming,ready,via;
    Impl(U32 n,std::vector<Link> roads,U32 count,Timetable table,U32 mask)
        :nodes(n),ids(count),access(mask),edges(std::move(roads)),timetable(std::move(table)) {
        if (!ids || ids>max_ids || !access || !supported(nodes,edges,timetable))
            throw std::invalid_argument("unsupported local transit profile");
        slots.reset(new Slot[ids]);
        live.resize((ids+63)/64);
        gates.resize(edges.size());
        active.reserve(edges.size());
        incoming.assign(n,absent);
        ready.resize(n);
        via.resize(n*n);
        for (U32 i=0;i<edges.size();++i) {
            auto& head=incoming[edges[i].to];
            gates[i].previous=head;
            head=static_cast<U8>(i);
        }
        for (U32 i=0;i<timetable.lines.size();++i)
            gates[timetable.lines[i].link].service=static_cast<U8>(i);
    }
    bool allowed(Passage p) const noexcept {return p.capacity && (p.access&access);}
    bool present(TripId id) const noexcept {
        return id<ids && (live[id/64]&(U64{1}<<(id%64)));
    }
    U32 relative() const noexcept {return static_cast<U32>(clock-epoch);}
    bool accepts(const Request& r) const noexcept {
        return r.id<ids && r.origin<nodes && r.destination<nodes && r.priority<=max_priority &&
               r.units==1 && r.access==access && !present(r.id);
    }
    void record(U16 id) noexcept {
        live[id/64]|=U64{1}<<(id%64);
        ++total;
    }
    void plan(U16 id) noexcept {
        auto& s=slots[id];
        s.link=absent;
        s.stage=Stage::pending;
        pending.put(slots.get(),id);
    }
    void queue(U16 id,U8 link) {
        auto& g=gates[link];
        if (!g.active) {
            active.push_back(link);
            g.active=true;
        }
        auto& s=slots[id];
        s.stage=Stage::queued;
        s.link=link;
        g.incoming.put(slots.get(),id);
    }
    void schedule(U16 id,Tick deadline) noexcept {
        const auto index=deadline%64;
        occupied|=U64{1}<<index;
        wheel[index].put(slots.get(),id);
        ++moving;
    }
    void build(U8 destination) noexcept {
        // Linear selection avoids heap traffic on tiny networks. Positive
        // weights mean every equal-cost candidate for u is known before u
        // is settled. Always retain the smaller original first link.
        constexpr auto inf=std::numeric_limits<U64>::max();
        U64 distance[max_nodes];
        std::fill_n(distance,nodes,inf);
        distance[destination]=0;
        auto* first=via.data()+destination*nodes;
        std::fill_n(first,nodes,absent);
        // Bit 63 denotes settled. The widest finite simple path here is
        // at most 254 * UINT32_MAX, so no reachable cost uses that bit.
        constexpr auto settled=U64{1}<<63;
        for (;;) {
            U32 node=0;
            auto best=settled;
            for (U32 k=0;k<nodes;++k) if (distance[k]<best) {
                node=k;
                best=distance[k];
            }
            if (best==settled) break;
            distance[node]=best|settled;
            for (auto id=incoming[node];id!=absent;id=gates[id].previous) {
                const auto& e=edges[id];
                const auto& p=e.passage;
                const auto d=distance[e.from];
                if ((d!=inf && d>=settled) || !allowed(p)) continue;
                const auto trial=best+p.ticks+p.penalty;
                if (trial<d || (trial==d && id<first[e.from])) {
                    first[e.from]=id;
                    distance[e.from]=trial;
                }
            }
        }
        ready[destination]=1;
    }
    Tick next_service(U8 index) const noexcept {
        if (index==absent) return clock;
        const auto& line=timetable.lines[index];
        const auto p=static_cast<U32>(clock%line.period);
        const auto& offsets=line.offsets;
        const auto it=std::lower_bound(offsets.begin(),offsets.end(),p);
        const Tick wait=it==offsets.end()?Tick{line.period}-p+offsets.front():*it-p;
        return clock+wait;
    }
    void decide(U16 id) {
        auto& s=slots[id];
        if (s.node==s.destination) {
            arrivals.push_back({id,epoch+s.start,clock,s.waited+(relative()-s.ready),s.hops});
            live[id/64]&=~(U64{1}<<(id%64));
            --total;
            return;
        }
        if (!ready[s.destination]) build(s.destination);
        const auto edge=via[s.destination*nodes+s.node];
        if (edge!=absent) queue(id,edge);
        else {
            s.stage=Stage::blocked;
            s.link=absent;
            blocked.put(slots.get(),id);
        }
    }
    template<bool report> void release(std::vector<Admission>* admissions) {
        auto* data=slots.get();
        std::size_t write=0;
        for (auto index:active) {
            auto& g=gates[index];
            if (!g.size()) {g.active=false;continue;}
            const auto p=edges[index].passage;
            const auto quota=next_service(g.service)==clock?p.capacity:0;
            const auto end=clock+p.ticks;
            const auto now=relative();
            const auto enter=[&](U16 id) {
                auto& s=data[id];
                s.stage=Stage::moving;
                s.entered=now;
                s.duration=static_cast<U8>(p.ticks);
                s.waited+=now-s.ready;
                ++s.hops;
                schedule(id,end);
                if constexpr (report) admissions->push_back({id,index,1,clock,end});
            };
            auto& heap=g.heap;
            if (g.size()<=quota) {
                g.incoming.drain(data,enter);
                for (auto r:heap) enter(static_cast<U16>(r));
                heap.clear();
                g.active=false;
            } else {
                const auto cmp=std::greater<U64>{};
                const bool rebuild=heap.empty();
                g.incoming.drain(data,[&](U16 id){
                    auto& s=data[id];
                    heap.push_back((U64{s.priority}<<48)|(U64{s.ready}<<16)|id);
                    if (!rebuild) std::push_heap(heap.begin(),heap.end(),cmp);
                });
                if (rebuild) std::make_heap(heap.begin(),heap.end(),cmp);
                for (U32 k=0;k<quota;++k) {
                    std::pop_heap(heap.begin(),heap.end(),cmp);
                    enter(static_cast<U16>(heap.back()));
                    heap.pop_back();
                }
                active[write++]=index;
            }
        }
        active.resize(write);
    }
    Journey expand(U16 id) const noexcept {
        auto& s=slots[id];
        const auto on_road=s.stage==Stage::moving;
        const auto entered=on_road?epoch+s.entered:0;
        return {{id,s.origin,s.destination,access,s.priority},s.node,s.stage,
            s.link==absent?no_link:s.link,epoch+s.start,epoch+s.ready,
            entered,on_road?entered+s.duration:0,s.waited,s.hops};
    }
    void import_trip(const Journey& j) {
        const auto id=static_cast<U16>(j.request.id);
        const auto link=static_cast<U8>(j.link);
        record(id);
        auto& s=slots[id];
        s={static_cast<U32>(j.start-epoch),static_cast<U32>(j.ready-epoch),0,
           static_cast<U32>(j.waited),static_cast<U32>(j.hops),
           static_cast<U16>(j.request.priority),none,static_cast<U8>(j.request.origin),
           static_cast<U8>(j.request.destination),static_cast<U8>(j.node),link,0,j.stage};
        switch (j.stage) {
        case Stage::pending: plan(id);break;
        case Stage::blocked: blocked.put(slots.get(),id);break;
        case Stage::queued: queue(id,link);break;
        case Stage::moving:
            s.entered=static_cast<U32>(j.entered-epoch);
            s.duration=static_cast<U8>(j.due-j.entered);
            schedule(id,j.due);
            break;
        }
    }
};

LocalTransit::LocalTransit(U32 nodes,std::vector<Link> links,U32 ids,Timetable table,U32 access)
    :impl_(std::make_unique<Impl>(nodes,std::move(links),ids,std::move(table),access)) {}
LocalTransit::~LocalTransit()=default;
LocalTransit::LocalTransit(LocalTransit&&) noexcept=default;
LocalTransit& LocalTransit::operator=(LocalTransit&&) noexcept=default;
Tick LocalTransit::now() const noexcept {return impl_->clock;}
Tick LocalTransit::next_action() const noexcept {
    auto& p=*impl_;
    if (p.pending.count) return p.clock;
    auto next=p.occupied?p.clock+std::countr_zero(std::rotr(p.occupied,static_cast<int>(p.clock%64))):UINT64_MAX;
    for (auto edge:p.active) {
        if (next==p.clock) break;
        const auto& g=p.gates[edge];
        if (g.size()) next=std::min(next,p.next_service(g.service));
    }
    return next;
}
bool LocalTransit::skip_to(Tick t) noexcept {
    auto& p=*impl_;
    if (t==p.clock) return true;
    if (t<p.clock || t>last_clock || (p.total && t-p.epoch>UINT32_MAX) || t>next_action()) return false;
    p.clock=t;
    if (!p.total) p.epoch=t;
    p.arrivals.clear();
    return true;
}
Traffic LocalTransit::counts() const noexcept {
    auto& p=*impl_;
    return {p.pending.count,p.total-p.pending.count-p.blocked.count-p.moving,p.moving,p.blocked.count};
}
std::size_t LocalTransit::queue_size(LinkId id) const {return impl_->gates.at(id).size();}
std::span<const Link> LocalTransit::links() const noexcept {return impl_->edges;}
bool LocalTransit::submit(Request r) {
    auto& p=*impl_;
    if (!p.accepts(r)) return false;
    const auto id=static_cast<U16>(r.id);
    const auto t=p.relative();
    p.record(id);
    p.slots[id]={t,t,0,0,0,static_cast<U16>(r.priority),none,static_cast<U8>(r.origin),
        static_cast<U8>(r.destination),static_cast<U8>(r.origin),absent,0,Stage::pending};
    p.pending.put(p.slots.get(),id);
    return true;
}
void LocalTransit::change(LinkId id,Passage next) {
    auto& p=*impl_;
    auto& current=p.edges.at(id).passage;
    if (!valid(next)) throw std::invalid_argument("invalid local passage");
    const auto was=p.allowed(current),open=p.allowed(next);
    if (was!=open || (open && current.ticks+current.penalty!=next.ticks+next.penalty))
        std::fill(p.ready.begin(),p.ready.end(),U8{0});
    current=next;
    auto replan=[&](U16 k){p.plan(k);};
    if (was && !open) {
        auto& g=p.gates[id];
        g.incoming.drain(p.slots.get(),replan);
        for (auto key:g.heap) replan(static_cast<U16>(key));
        g.heap.clear();
    }
    if (!was && open) p.blocked.drain(p.slots.get(),replan);
}
std::span<const Arrival> LocalTransit::step(std::vector<Admission>* admissions) {
    auto& p=*impl_;
    if (p.clock>=last_clock || p.relative()==UINT32_MAX)
        throw std::overflow_error("local transit time exhausted");
    p.arrivals.clear();
    p.pending.drain(p.slots.get(),[&](U16 id){p.decide(id);});
    const auto index=p.clock%64;
    auto& group=p.wheel[index];
    if (group.count) {
        p.occupied&=~(U64{1}<<index);
        p.moving-=group.count;
        group.drain(p.slots.get(),[&](U16 id) {
            auto& s=p.slots[id];
            s.node=static_cast<U8>(p.edges[s.link].to);
            s.ready=p.relative();
            p.decide(id);
        });
    }
    if (admissions) {
        admissions->clear();
        p.release<true>(admissions);
        std::sort(admissions->begin(),admissions->end(),[](auto& a,auto& b){return a.id<b.id;});
    } else p.release<false>(nullptr);
    std::sort(p.arrivals.begin(),p.arrivals.end(),[](auto& a,auto& b){return a.id<b.id;});
    ++p.clock;
    if (!p.total) p.epoch=p.clock;
    return p.arrivals;
}
std::optional<Journey> LocalTransit::find(TripId id) const noexcept {
    if (!impl_->present(id)) return std::nullopt;
    return impl_->expand(static_cast<U16>(id));
}
void LocalTransit::copy_journeys(std::vector<Journey>& out) const {
    auto& p=*impl_;
    out.clear();
    out.reserve(p.total);
    U32 base=0;
    for (auto bits:p.live) {
        while (bits) {
            out.push_back(p.expand(static_cast<U16>(base+std::countr_zero(bits))));
            bits&=bits-1;
        }
        base+=64;
    }
}
TransitState LocalTransit::snapshot() const {
    auto& p=*impl_;
    TransitState state{p.clock,p.nodes,p.edges,{},p.timetable};
    copy_journeys(state.journeys);
    return state;
}
bool LocalTransit::restore(const TransitState& state) {
    auto& p=*impl_;
    if (state.now>last_clock || state.journeys.size()>p.ids ||
        !supported(state.nodes,state.links,state.timetable)) return false;
    auto base=state.now;
    for (const auto& j:state.journeys) {
        if (j.request.id>=p.ids || j.request.units!=1 || j.request.access!=p.access ||
            j.request.priority>max_priority || j.start>state.now || state.now-j.start>UINT32_MAX ||
            j.hops>UINT32_MAX || j.waited>UINT32_MAX || (j.stage==Stage::moving &&
            (j.entered>=j.due || j.due-j.entered>max_ticks))) return false;
        base=std::min(base,j.start);
    }
    // Reuse the full solver's validation, including blocked reachability,
    // duplicate-id checks, previous hop timing, gate and queue legality.
    Transit reference(1,{});
    if (!reference.restore(state)) return false;
    auto next=std::make_unique<Impl>(state.nodes,state.links,p.ids,state.timetable,p.access);
    next->clock=state.now;
    next->epoch=base;
    for (auto& j:state.journeys) next->import_trip(j);
    impl_=std::move(next);
    return true;
}
U64 LocalTransit::payload_bytes() const noexcept {
    auto& p=*impl_;
    U64 result=p.ids*sizeof(Slot)+bytes(p.edges)+bytes(p.timetable.lines)+bytes(p.live)+
        bytes(p.gates)+bytes(p.active)+bytes(p.arrivals)+bytes(p.incoming)+bytes(p.ready)+bytes(p.via);
    for (auto& l:p.timetable.lines) result+=bytes(l.offsets);
    for (auto& g:p.gates) result+=bytes(g.heap);
    return result;
}
} // namespace meridian
