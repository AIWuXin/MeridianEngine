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

U64 rank_key(const Slot* slots,U16 id) noexcept {
    const auto& s=slots[id];
    return (U64{s.priority}<<48)|(U64{s.ready}<<16)|id;
}
// Two levels of set bits preserve ascending id, including when the
// input list is reversed by a handoff. Words are initialized on first
// use, not cleared for every short interval.
struct Arrived {
    U64 blocks=0;
    U64 bits[64];
    void add(U16 id) noexcept {
        const auto index=id/64;
        const auto bit=U64{1}<<index;
        const auto value=U64{1}<<(id%64);
        if (blocks&bit) bits[index]|=value;
        else {bits[index]=value;blocks|=bit;}
    }
    template<class Fn> void gather(Fn issue) const {
        for (auto occupied=blocks;occupied;occupied&=occupied-1) {
            const auto index=std::countr_zero(occupied);
            for (auto word=bits[index];word;word&=word-1)
                issue(static_cast<U16>(index*64+std::countr_zero(word)));
        }
    }
};
struct Chain {
    U16 head=none,tail=none;
    void append(Slot* slots,U16 id) noexcept {
        if (head==none) head=id;
        else slots[tail].next=id;
        slots[id].next=none;
        tail=id;
    }
    U16 take(const Slot* slots) noexcept {
        const auto id=head;
        head=slots[id].next;
        if (head==none) tail=none;
        return id;
    }
};
struct Gate {
    // Keep newcomers in intrusive lists. Only contended lanes need a
    // rank heap. A rank is exactly (priority:16, queue start:32, id:16).
    std::vector<U64> heap;
    List incoming;
    std::array<Chain,2> queues;
    U16 queued=0;
    U8 service=absent,previous=absent;
    bool active=false;
    std::size_t size() const noexcept {return heap.size()+incoming.count+queued;}
    template<class F> void drain(Slot* slots,F&& use) {
        incoming.drain(slots,use);
        for (auto& q:queues) while (q.head!=none) use(q.take(slots));
        queued=0;
        for (auto key:heap) use(static_cast<U16>(key));
        heap.clear();
    }
    // Only append a provably monotone batch. Old ages after a replan, a
    // third priority or a large batch use the general heap. Do all checks
    // first, so falling back never loses a member of the incoming list.
    bool append_pair(Slot* slots) noexcept {
        constexpr U32 capacity=32;
        if (!heap.empty() || incoming.count>capacity) return false;
        if (!incoming.count) return true;
        std::array<U64,capacity> batch;
        U32 n=0;
        bool ordered=true;
        for (auto id=incoming.head;id!=none;id=slots[id].next) {
            const auto priority=slots[id].priority;
            if (priority>1) return false;
            const auto tail=queues[priority].tail;
            const auto key=rank_key(slots,id);
            if (tail!=none && key<rank_key(slots,tail)) return false;
            if (n && key<batch[n-1]) ordered=false;
            batch[n++]=key;
        }
        if (!ordered) std::sort(batch.begin(),batch.begin()+n);
        for (U32 i=0;i<n;++i)
            queues[batch[i]>>48].append(slots,static_cast<U16>(batch[i]));
        queued+=incoming.count;
        incoming={};
        return true;
    }
    void merge_heap(Slot* slots) {
        const auto cmp=std::greater<U64>{};
        const bool rebuild=heap.empty();
        if (queued) {
            for (auto& q:queues) while (q.head!=none)
                heap.push_back(rank_key(slots,q.take(slots)));
            queued=0;
        }
        incoming.drain(slots,[&](U16 id){
            heap.push_back(rank_key(slots,id));
            if (!rebuild) std::push_heap(heap.begin(),heap.end(),cmp);
        });
        if (rebuild) std::make_heap(heap.begin(),heap.end(),cmp);
    }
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
    U32 nodes,ids,access,capacity;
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
    bool prefer_pair=false,prefer_mask=false,masked=false,ordered=false;
    U64 active_bits=0;
    bool active_mask(bool enable) noexcept {
        prefer_mask=enable;
        const bool use=enable && gates.size()<=64;
        if (use==masked) return masked;
        if (use) {
            for (auto link:active) {
                active_bits|=U64{1}<<link;
                gates[link].active=false;
            }
            active.clear();
        } else {
            // 'active' reserves the entire graph at construction.
            while (active_bits) {
                const auto link=static_cast<U8>(std::countr_zero(active_bits));
                active_bits&=active_bits-1;
                gates[link].active=true;
                active.push_back(link);
            }
        }
        return masked=use;
    }

    // Reverse adjacency plus a lazy row of original first links per
    // destination. A mixed profile never enters this solver.
    std::vector<U8> incoming,ready,via;
    Impl(U32 n,std::vector<Link> roads,U32 count,Timetable table,U32 mask)
        :nodes(n),ids(count),access(mask),capacity(count),edges(std::move(roads)),timetable(std::move(table)) {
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
        if (masked) active_bits|=U64{1}<<link;
        else if (!g.active) {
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
    void receipt(U16 id) {
        const auto& s=slots[id];
        arrivals.push_back({id,epoch+s.start,clock,s.waited+(relative()-s.ready),s.hops});
    }
    template<bool indexed> void decide(U16 id,Arrived& landed) {
        auto& s=slots[id];
        if (s.node==s.destination) {
            if constexpr (indexed) landed.add(id);
            else receipt(id);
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
    template<bool indexed> void advance() {
        Arrived landed;
        pending.drain(slots.get(),[&](U16 id){decide<indexed>(id,landed);});
        const auto index=clock%64;
        auto& group=wheel[index];
        if (group.count) {
            occupied&=~(U64{1}<<index);
            moving-=group.count;
            group.drain(slots.get(),[&](U16 id) {
                auto& s=slots[id];
                s.node=static_cast<U8>(edges[s.link].to);
                s.ready=relative();
                decide<indexed>(id,landed);
            });
        }
        // No submit, release or public callback can reuse a just retired
        // slot before the gather. Arrival values are read at the same tick.
        if constexpr (indexed) landed.gather([&](U16 id){receipt(id);});
    }
    template<bool report> void release(std::vector<Admission>* admissions) {
        auto* data=slots.get();
        auto issue=[&](U8 index) {
            auto& g=gates[index];
            const auto waiting=g.size();
            if (!waiting) return false;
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
            if (waiting<=quota) {
                g.drain(data,enter);
                return false;
            }
            if (prefer_pair && g.append_pair(data)) {
                for (U32 k=0;k<quota;++k) {
                    auto& q=g.queues[g.queues[0].head==none?1:0];
                    enter(q.take(data));
                    --g.queued;
                }
            } else {
                const auto cmp=std::greater<U64>{};
                g.merge_heap(data);
                auto& heap=g.heap;
                for (U32 k=0;k<quota;++k) {
                    std::pop_heap(heap.begin(),heap.end(),cmp);
                    enter(static_cast<U16>(heap.back()));
                    heap.pop_back();
                }
            }
            return true;
        };
        if (masked) {
            auto bits=active_bits;
            while (bits) {
                const auto index=static_cast<U8>(std::countr_zero(bits));
                bits&=bits-1;
                if (!issue(index)) active_bits&=~(U64{1}<<index);
            }
        } else {
            std::size_t write=0;
            for (auto index:active) {
                if (issue(index)) active[write++]=index;
                else gates[index].active=false;
            }
            active.resize(write);
        }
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
    auto check=[&](U8 edge) {
        const auto& g=p.gates[edge];
        if (g.size()) next=std::min(next,p.next_service(g.service));
    };
    if (p.masked) {
        for (auto bits=p.active_bits;bits && next!=p.clock;bits&=bits-1)
            check(static_cast<U8>(std::countr_zero(bits)));
    } else for (auto edge:p.active) {
        if (next==p.clock) break;
        check(edge);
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
        p.gates[id].drain(p.slots.get(),replan);
    }
    if (!was && open) p.blocked.drain(p.slots.get(),replan);
}
void LocalTransit::prefer_two_queues(bool enabled) noexcept {impl_->prefer_pair=enabled;}
bool LocalTransit::prefer_active_mask(bool enabled) noexcept {return impl_->active_mask(enabled);}
bool LocalTransit::prefer_arrival_mask(bool enabled) noexcept {
    impl_->ordered=enabled;
    return enabled && impl_->ids<=4096;
}
std::span<const Arrival> LocalTransit::step(std::vector<Admission>* admissions) {
    auto& p=*impl_;
    if (p.clock>=last_clock || p.relative()==UINT32_MAX)
        throw std::overflow_error("local transit time exhausted");
    p.arrivals.clear();
    const bool gather=p.ordered && p.ids<=4096;
    if (gather) p.advance<true>();
    else p.advance<false>();
    if (admissions) {
        admissions->clear();
        p.release<true>(admissions);
        std::sort(admissions->begin(),admissions->end(),[](auto& a,auto& b){return a.id<b.id;});
    } else p.release<false>(nullptr);
    if (!gather) std::sort(p.arrivals.begin(),p.arrivals.end(),[](auto& a,auto& b){return a.id<b.id;});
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
    next->prefer_pair=p.prefer_pair;
    next->ordered=p.ordered;
    next->active_mask(p.prefer_mask);
    next->clock=state.now;
    next->epoch=base;
    for (auto& j:state.journeys) next->import_trip(j);
    impl_=std::move(next);
    return true;
}
bool LocalTransit::restart_empty(Tick at,std::span<const Passage> passages,U32 count,U32 access) {
    auto& p=*impl_;
    if (p.total || at>last_clock || !count || count>max_ids || !access ||
        passages.size()!=p.edges.size() || !std::ranges::all_of(passages,valid)) return false;
    // Allocate before committing. Dead slot contents are unobservable:
    // submit writes all fields before scheduling, live is initially zero.
    if (count>p.capacity) {
        std::unique_ptr<Slot[]> larger(new Slot[count]);
        p.live.reserve((count+63)/64);
        p.slots=std::move(larger);
        p.capacity=count;
    }
    p.ids=count;
    p.live.assign((count+63)/64,0);
    p.access=access;
    p.epoch=p.clock=at;
    p.arrivals.clear();
    // With no outstanding ids every active list and queue is empty.
    // Keep reverse adjacency and periodic lines, invalidate all route rows.
    std::fill(p.ready.begin(),p.ready.end(),U8{0});
    for (U32 i=0;i<passages.size();++i) p.edges[i].passage=passages[i];
    return true;
}
U64 LocalTransit::payload_bytes() const noexcept {
    auto& p=*impl_;
    U64 result=p.capacity*sizeof(Slot)+bytes(p.edges)+bytes(p.timetable.lines)+bytes(p.live)+
        bytes(p.gates)+bytes(p.active)+bytes(p.arrivals)+bytes(p.incoming)+bytes(p.ready)+bytes(p.via);
    for (auto& l:p.timetable.lines) result+=bytes(l.offsets);
    for (auto& g:p.gates) result+=bytes(g.heap);
    return result;
}
} // namespace meridian
