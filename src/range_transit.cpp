#include <meridian/range_transit.hpp>
#include <meridian/directions.hpp>
#include "journey_check.hpp"
#include "run_index.hpp"
#include "services.hpp"
#include <algorithm>
#include <iterator>
#include <map>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;

bool same(Journey a,const Journey& b) noexcept {
    a.request.id=b.request.id;
    return a==b;
}
bool fits(TripId id,U32 n) noexcept {return n && n-1<=UINT64_MAX-id;}

void append(TransitRuns& to,const Journey& j,U32 n) {
    auto& v=to.heads.journeys;
    if (!v.empty() && j.request.id-v.back().request.id==to.lengths.back() && same(j,v.back())) {
        to.lengths.back()+=n;
    } else {
        v.push_back(j);
        to.lengths.push_back(n);
    }
}
template<class Output>
void normalize(std::vector<Output>& items) {
    std::sort(items.begin(),items.end(),[](const auto& a,const auto& b){return a.first.id<b.first.id;});
    std::size_t used=0;
    for (const auto& x:items) {
        if (used) {
            auto& prev=items[used-1];
            auto prototype=prev.first;
            prototype.id=x.first.id;
            if (x.first.id-prev.first.id==prev.count && x.first==prototype) {
                prev.count+=x.count;
                continue;
            }
        }
        items[used++]=x;
    }
    items.resize(used);
}

using Run=detail::RunIndex::Run;

struct Later {
    bool operator()(const Run* a,const Run* b) const noexcept {return a->rank()>b->rank();}
};
bool allows(const Passage& p,const Request& r) noexcept {
    return r.units<=p.capacity && (r.access&p.access);
}

// Runs never overlap, so no other participant can rank between two
// members of the same run. Each budget or edge can cut at most one run
// per step. Heap construction is unnecessary if everyone can pass at once.
struct Queue {
    struct Entry {
        Run* run;
        Tick ready;
        TripId id;
        U32 priority;
        explicit Entry(Run* r):run(r),ready(r->j.ready),id(r->id()),priority(r->j.request.priority) {}
        bool operator<(const Entry& other) const noexcept {
            if (priority!=other.priority) return priority>other.priority;
            if (ready!=other.ready) return ready>other.ready;
            return id>other.id;
        }
    };
    // Most lanes and decision batches drain without a comparison.
    // Materialize ranking keys only if somebody must wait. At most one
    // of the two arrays contains live pointers, even after a closure.
    std::vector<Run*> incoming;
    std::vector<Entry> heap;
    U32 people{};
    U64 load{};
    bool active{};
    void add(Run* r) {
        if (heap.empty()) incoming.push_back(r);
        else {
            heap.emplace_back(r);
            std::push_heap(heap.begin(),heap.end());
        }
        people+=r->n;
        load+=r->load();
    }
    void pop() noexcept {
        std::pop_heap(heap.begin(),heap.end());
        const auto* r=heap.back().run;
        people-=r->n;
        load-=r->load();
        heap.pop_back();
    }
    void retain_tail(Run* r,U32 passed) noexcept {
        // The next id in this run still precedes every competing id
        // of the same rank. Replacing the root preserves heap order.
        heap.front()=Entry{r};
        people-=passed;
        load-=U64{passed}*r->j.request.units;
    }
    Run* first() {
        if (heap.empty()) {
            heap.reserve(incoming.size());
            for (auto* r:incoming) heap.emplace_back(r);
            incoming.clear();
            std::make_heap(heap.begin(),heap.end());
        }
        return heap.front().run;
    }
    template<class Visit> void each(Visit visit) const {
        for (auto* r:incoming) visit(r);
        for (const auto& e:heap) visit(e.run);
    }
    template<class Remove> void filter(Remove remove) {
        std::erase_if(incoming,remove);
        if (std::erase_if(heap,[&](const Entry& e){return remove(e.run);}))
            std::make_heap(heap.begin(),heap.end());
    }
    void clear() noexcept {
        heap.clear();
        incoming.clear();
        people=0;
        load=0;
    }
};
} // namespace

bool TransitRuns::valid(U32 capacity) const noexcept {
    const auto& v=heads.journeys;
    if (v.size()!=lengths.size()) return false;
    for (std::size_t i=0;i<v.size();++i) {
        const auto id=v[i].request.id;
        const auto n=lengths[i];
        if (!fits(id,n) || n>capacity) return false;
        capacity-=n;
        if (i) {
            const auto& previous=v[i-1];
            if (id<=previous.request.id) return false;
            const auto distance=id-previous.request.id;
            if (distance<lengths[i-1] || (distance==lengths[i-1] && same(previous,v[i]))) return false;
        }
    }
    return true;
}
TransitState TransitRuns::expand(U32 max_trips) const {
    if (!valid()) throw std::invalid_argument("malformed trip ranges");
    std::size_t count=0;
    for (auto n:lengths) count+=n;
    if (count>max_trips) throw std::length_error("trip expansion limit");
    TransitState result{heads.now,heads.nodes,heads.links,{},heads.timetable};
    auto& v=result.journeys;
    v.reserve(count);
    for (std::size_t i=0;i<lengths.size();++i) {
        const auto& j=heads.journeys[i];
        for (U32 k=0;k<lengths[i];++k) v.emplace_back(j).request.id+=k;
    }
    return result;
}
TransitRuns TransitRuns::compress(TransitState rows) {
    if (rows.journeys.size()>UINT32_MAX) throw std::length_error("too many trips");
    auto data=std::move(rows.journeys);
    rows.journeys.clear();
    TransitRuns result{std::move(rows),{}};
    const auto order=[](const Journey& a,const Journey& b){return a.request.id<b.request.id;};
    if (!std::is_sorted(data.begin(),data.end(),order)) std::sort(data.begin(),data.end(),order);
    for (std::size_t i=0;i<data.size();++i) {
        if (i && data[i].request.id==data[i-1].request.id)
            throw std::invalid_argument("duplicate trip id");
        append(result,data[i],1);
    }
    return result;
}

struct RangeTransit::Impl {
    U32 limit;
    Routes graph;
    std::unique_ptr<detail::ScheduledRoutes> service;
    Tick now{};
    // Stable pointers. The map also detects partial overlap without
    // allocating a per-id index and serves point queries after splits.
    detail::RunIndex live;
    std::map<Tick,std::vector<Run*>> exits;
    std::vector<Queue> lanes;
    std::vector<LinkId> active;
    Queue pending;
    std::vector<Run*> blocked;
    std::vector<ArrivalRun> arrivals;
    Traffic traffic;
    RangeStats counters;

    Impl(U32 nodes,std::vector<Link> links,U32 caches):
        limit(caches),graph(nodes,std::move(links),caches),lanes(graph.links().size()) {}

    void services(Timetable table) {
        if (table==Timetable{}) service.reset();
        else service=std::make_unique<detail::ScheduledRoutes>(graph,std::move(table),limit);
    }
    const Run* locate(TripId id) const noexcept {return live.find(id); }
    void enqueue(Run* r) {
        auto& q=lanes[r->j.link];
        if (!q.active) {
            active.push_back(r->j.link);
            q.active=true;
        }
        q.add(r);
        traffic.queued+=r->n;
    }
    void plan_later(Run* r) {
        auto& j=r->j;
        j.stage=Stage::pending;
        j.link=no_link;
        j.entered=j.due=0;
        pending.add(r);
        traffic.pending+=r->n;
    }
    void install(Run* r) {
        switch (r->j.stage) {
        case Stage::pending: plan_later(r); break;
        case Stage::queued: enqueue(r); break;
        case Stage::moving: exits[r->j.due].push_back(r); traffic.moving+=r->n; break;
        case Stage::blocked: blocked.push_back(r); traffic.blocked+=r->n; break;
        }
    }

    void change(LinkId edge,Passage after) {
        if (edge>=lanes.size()) throw std::out_of_range("invalid link");
        auto before=graph.links()[edge].passage;
        graph.change(edge,after);
        if (before==after) return;
        if (service) service->invalidate(graph);
        if (after.capacity<before.capacity || (before.access & ~after.access)) {
            auto& q=lanes[edge];
            q.filter([&](Run* r) {
                if (allows(after,r->j.request)) return false;
                traffic.queued-=r->n;
                q.people-=r->n;
                q.load-=r->load();
                plan_later(r);
                return true;
            });
        }
        if (after.capacity && (after.capacity>before.capacity || (after.access & ~before.access))) {
            std::size_t used=0;
            for (auto* r:blocked) {
                const auto& request=r->j.request;
                if (!allows(before,request) && allows(after,request)) {
                    traffic.blocked-=r->n;
                    plan_later(r);
                } else blocked[used++]=r;
            }
            blocked.resize(used);
        }
    }

    template<bool weighted,class Visit>
    void take(Queue& q,U32 capacity,Visit&& visit) {
        if (!q.people || !capacity) return;
        if (capacity>=(weighted?q.load:q.people)) {
            q.each(visit);
            q.clear();
            return;
        }
        while (capacity && q.people) {
            auto* r=q.first();
            const auto cost=weighted?r->j.request.units:1u;
            const auto admitted=std::min(r->n,capacity/cost);
            if (!admitted) break; // A lighter, later trip must not bypass this one.
            if (admitted==r->n) q.pop();
            else {
                auto tail=r->j;
                tail.request.id+=admitted;
                auto* remainder=live.insert(tail,r->n-admitted);
                q.retain_tail(remainder,admitted);
                r->n=admitted;
                ++counters.splits;
            }
            capacity-=admitted*cost;
            visit(r);
        }
    }
    void finish(Run* r) {
        const auto& j=r->j;
        arrivals.push_back({{r->id(),j.start,now,j.waited,j.hops},r->n});
        live.erase(r);
    }
    void move_in() {
        if (exits.empty() || exits.begin()->first!=now) return;
        for (auto* r:exits.begin()->second) {
            auto& j=r->j;
            traffic.moving-=r->n;
            j.node=graph.links()[j.link].to;
            j.ready=now;
            if (j.node==j.request.destination) finish(r);
            else plan_later(r);
        }
        exits.erase(exits.begin());
    }
    void decide(Run* r) {
        auto& j=r->j;
        const auto& req=j.request;
        traffic.pending-=r->n;
        ++counters.decisions;
        counters.trips_decided+=r->n;
        if (j.node==req.destination) {
            j.waited+=now-j.ready;
            finish(r);
            return;
        }
        j.link=service && service->timed()?
            service->plan(j.node,req.destination,now,{req.access,req.units}).via:
            graph.first_link(j.node,req.destination,req.access,req.units);
        if (j.link==no_link) {
            j.stage=Stage::blocked;
            traffic.blocked+=r->n;
            blocked.push_back(r);
        } else {
            j.stage=Stage::queued;
            enqueue(r);
        }
    }
    void advance(U32 limit_trips,std::vector<AdmissionRun>* trace,std::span<const std::uint8_t> filter) {
        if (!filter.empty() && (!trace || filter.size()!=lanes.size()))
            throw std::invalid_argument("invalid admission filter");
        if (now>UINT64_MAX-UINT32_MAX) throw std::overflow_error("transit time exhausted");
        arrivals.clear();
        if (trace) trace->clear();
        move_in();
        take<false>(pending,limit_trips,[this](Run* r){decide(r);});
        std::size_t used=0;
        for (auto id:active) {
            auto& q=lanes[id];
            if (q.people && (!service || service->open(id,now))) {
                const auto pass=graph.links()[id].passage;
                const auto due=now+pass.ticks;
                auto& bucket=exits[due];
                const bool observe=trace && (filter.empty() || filter[id]);
                take<true>(q,pass.capacity,[&](Run* r) {
                    auto& j=r->j;
                    j.stage=Stage::moving;
                    j.entered=now;
                    j.due=due;
                    j.waited+=now-j.ready;
                    ++j.hops;
                    traffic.queued-=r->n;
                    traffic.moving+=r->n;
                    ++counters.admissions;
                    counters.trips_admitted+=r->n;
                    bucket.push_back(r);
                    if (observe) trace->push_back({{r->id(),id,j.request.units,now,due},r->n});
                });
            }
            q.active=q.people!=0;
            if (q.active) active[used++]=id;
        }
        active.resize(used);
        normalize(arrivals);
        if (trace) normalize(*trace);
        ++now;
    }

    std::optional<Tick> slot(LinkId edge,std::size_t skip=0) const noexcept {
        if (service) return service->slot(edge,now,skip);
        if (skip>UINT64_MAX-now) return std::nullopt;
        return now+skip;
    }
    std::optional<QueuePosition> position(TripId id) const {
        const auto* target=locate(id);
        if (!target || target->j.stage!=Stage::queued) return std::nullopt;
        const auto edge=target->j.link;
        const auto capacity=graph.links()[edge].passage.capacity;
        std::vector<Run*> earlier;
        lanes[edge].each([&](Run* r){if (r->rank()<target->rank()) earlier.push_back(r);});
        std::sort(earlier.rbegin(),earlier.rend(),Later{});
        std::size_t ahead=0,skip=0;
        U64 load=0;
        auto free=capacity;
        // A whole uniform part of the line can pass across many service
        // departures. Never iterate once per seat or once per departure.
        auto consume=[&](U32 n,U32 units) {
            ahead+=n;
            load+=U64{n}*units;
            const auto here=free/units;
            if (n<=here) {
                free-=n*units;
                return;
            }
            n-=here;
            const auto per=capacity/units;
            skip+=1+(n-1)/per;
            free=capacity-(1+(n-1)%per)*units;
        };
        for (const auto* r:earlier) consume(r->n,r->j.request.units);
        const auto units=target->j.request.units;
        consume(static_cast<U32>(id-target->id()),units);
        if (free<units) ++skip;
        return QueuePosition{edge,ahead,load,slot(edge),slot(edge,skip)};
    }
};

RangeTransit::RangeTransit(U32 nodes,std::vector<Link> links,U32 limit):
    impl_(std::make_unique<Impl>(nodes,std::move(links),limit)) {}
RangeTransit::~RangeTransit()=default;
RangeTransit::RangeTransit(RangeTransit&&) noexcept=default;
RangeTransit& RangeTransit::operator=(RangeTransit&&) noexcept=default;
Tick RangeTransit::now() const noexcept {return impl_->now;}
Tick RangeTransit::next_action() const noexcept {
    const auto& p=*impl_;
    if (p.pending.people) return p.now;
    auto next=p.exits.empty()?UINT64_MAX:p.exits.begin()->first;
    for (auto id:p.active) if (p.lanes[id].people) {
        if (auto at=p.slot(id)) next=std::min(next,*at);
        if (next==p.now) break;
    }
    return next;
}
bool RangeTransit::skip_to(Tick at) noexcept {
    if (at==impl_->now) return true;
    if (at<impl_->now || at>UINT64_MAX-UINT32_MAX+1 || at>next_action()) return false;
    impl_->now=at;
    impl_->arrivals.clear();
    return true;
}
Traffic RangeTransit::counts() const noexcept {return impl_->traffic;}
RangeStats RangeTransit::stats() const noexcept {
    auto result=impl_->counters;
    result.runs=impl_->live.size();
    return result;
}
const Routes& RangeTransit::network() const noexcept {return impl_->graph;}
bool RangeTransit::prepare_regions(std::span<const NodeId> sizes,std::span<const RouteProfile> profiles,
                                   RegionOptions options,Executor* workers) {
    return impl_->graph.prepare_regions(sizes,profiles,options,workers);
}
bool RangeTransit::set_directions(std::span<const DirectionTable> tables) {
    return impl_->graph.set_directions(tables);
}
void RangeTransit::change(LinkId edge,Passage passage) {impl_->change(edge,passage);}
Hop RangeTransit::route(NodeId from,NodeId to,RouteProfile profile) {
    return impl_->graph.next(from,to,profile.access,profile.units);
}
void RangeTransit::set_timetable(Timetable table) {impl_->services(std::move(table));}
const Timetable& RangeTransit::timetable() const noexcept {
    static const Timetable none;
    return impl_->service?impl_->service->table():none;
}
bool RangeTransit::submit(Request first,U32 n) {
    auto& p=*impl_;
    if (!first.units || !first.access || first.origin>=p.graph.nodes() ||
        first.destination>=p.graph.nodes() || !fits(first.id,n) ||
        p.traffic.total()>UINT32_MAX-n) return false;
    const auto where=p.live.gap(first.id);
    if (where.next && where.next->id()-first.id<n) return false;
    Journey j{first,first.origin,Stage::pending,no_link,p.now,p.now,0,0,0,0};
    if (where.previous) {
        auto& prev=*where.previous;
        if (first.id-prev.id()<prev.n) return false;
        if (first.id-prev.id()==prev.n && same(j,prev.j)) {
            // Append to a current pending entry. Heap rank is unchanged.
            prev.n+=n;
            p.pending.people+=n;
            p.pending.load+=U64{n}*first.units;
            p.traffic.pending+=n;
            return true;
        }
    }
    p.plan_later(p.live.insert(where,j,n));
    return true;
}
std::optional<Journey> RangeTransit::find(TripId id) const noexcept {
    if (const auto* r=impl_->locate(id)) {
        auto j=r->j;
        j.request.id=id;
        return j;
    }
    return std::nullopt;
}
std::size_t RangeTransit::queue_size(LinkId edge) const {return impl_->lanes.at(edge).people;}
U64 RangeTransit::queue_load(LinkId edge) const {return impl_->lanes.at(edge).load;}
std::optional<QueuePosition> RangeTransit::queue_position(TripId id) const {return impl_->position(id);}
std::span<const ArrivalRun> RangeTransit::step(U32 budget,std::vector<AdmissionRun>* trace,
                                              std::span<const std::uint8_t> filter) {
    impl_->advance(budget,trace,filter);
    return impl_->arrivals;
}
TransitRuns RangeTransit::snapshot() const {
    const auto& p=*impl_;
    TransitRuns result;
    auto& state=result.heads;
    state.now=p.now;
    state.nodes=p.graph.nodes();
    state.links.assign(p.graph.links().begin(),p.graph.links().end());
    state.timetable=timetable();
    state.journeys.reserve(p.live.size());
    result.lengths.reserve(p.live.size());
    p.live.visit([&](const Run& r){append(result,r.j,r.n);});
    return result;
}
bool RangeTransit::restore(TransitRuns state) {
    auto& h=state.heads;
    if (h.now>UINT64_MAX-UINT32_MAX+1 || !state.valid()) return false;
    try {
        auto next=std::make_unique<Impl>(h.nodes,std::move(h.links),impl_->limit);
        next->now=h.now;
        next->services(std::move(h.timetable));
        for (std::size_t i=0;i<h.journeys.size();++i) {
            const auto& j=h.journeys[i];
            if (!detail::valid_journey(next->graph,h.now,j)) return false;
            next->install(next->live.insert(j,state.lengths[i]));
        }
        impl_.swap(next);
        return true;
    } catch (const std::invalid_argument&) {return false;}
      catch (const std::out_of_range&) {return false;}
}

} // namespace meridian
