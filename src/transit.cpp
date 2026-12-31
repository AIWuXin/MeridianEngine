#include <meridian/transit.hpp>
#include <meridian/directions.hpp>
#include "services.hpp"
#include "direction_data.hpp"
#include "journey_check.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <map>

#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace meridian {
namespace {
using Index = std::size_t;
// The low 16-bit id range is common for local queues. A large reservation
// can extend this to a million ids. Page bodies are still allocated lazily.
// Sparse external 64-bit ids use the same interface without sizing by max id.
class TripIndex {
    static constexpr Index missing=SIZE_MAX;
    static constexpr unsigned page_bits=8,side=1u<<page_bits;
    Index limit=side*side;
    struct Page {
        std::array<Index,side> values;
        std::array<std::uint64_t,side/64> active{};
        unsigned count=0;
        Page() { values.fill(missing); }
    };
    std::vector<std::unique_ptr<Page>> pages_;
    std::unordered_map<TripId,Index> other_;
    Index count_=0;
public:
    Index size() const noexcept { return count_; }
    void suggest_range(Index n) noexcept {
        // A late hint cannot invalidate an id already in the overflow map.
        if (other_.empty()) limit=std::max(limit,std::min<Index>(1u<<20,n));
    }
    // The page directory already visits these ids in ascending order.
    // A nonempty overflow map or a very sparse directory needs a final sort.
    bool ordered_scan() const noexcept {
        return other_.empty() && count_>=pages_.size();
    }
    Index lookup(TripId id) const noexcept {
        if (id<limit) {
            const auto page=static_cast<unsigned>(id)>>page_bits;
            if (page>=pages_.size() || !pages_[page]) return missing;
            return pages_[page]->values[id&(side-1)];
        }
        const auto it=other_.find(id);
        return it==other_.end()?missing:it->second;
    }
    bool contains(TripId id) const noexcept { return lookup(id)!=missing; }
    void emplace(TripId id,Index slot) {
        if (id<limit) {
            const auto page=static_cast<unsigned>(id)>>page_bits;
            if (page>=pages_.size()) pages_.resize(page+1);
            auto& block=pages_[page];
            if (!block) block=std::make_unique<Page>();
            block->values[id&(side-1)]=slot;
            block->active[(id&(side-1))/64]|=UINT64_C(1)<<(id%64);
            ++block->count;
        } else other_.emplace(id,slot);
        ++count_;
    }
    void erase(TripId id) {
        if (id<limit) {
            auto& page=*pages_[static_cast<unsigned>(id)>>page_bits];
            page.values[id&(side-1)]=missing;
            page.active[(id&(side-1))/64]&=~(UINT64_C(1)<<(id%64));
            --page.count;
        } else other_.erase(id);
        --count_;
    }
    template<class F> void visit(F&& consumer) const {
        for (const auto& page:pages_) if (page && page->count) {
            for (unsigned k=0;k<side;k+=64) {
                auto bits=page->active[k/64];
                while (bits) {
                    consumer(page->values[k+static_cast<unsigned>(std::countr_zero(bits))]);
                    bits&=bits-1;
                }
            }
        }
        for (auto& pair:other_) consumer(pair.second);
    }
};
struct Rank {
    std::uint32_t priority,units;
    Tick ready;
    TripId id;
    Index slot;
    bool operator<(const Rank& rhs) const noexcept {
        return std::tie(priority, ready, id) > std::tie(rhs.priority, rhs.ready, rhs.id);
    }
};
// Most intersections have room for the entire batch. Preserve a heap
// only for real contention. Input order cannot affect route or admission
// when the whole batch fits. Completions are always published in id order.
class Queue {
public:
    std::size_t size() const noexcept { return entries_.size()-first_; }
    void reserve(std::size_t n) { entries_.reserve(n); }
    void clear() noexcept {
        entries_.clear();
        units_=0;
        first_=sorted_=0;
        heap_=false;
    }
    bool empty() const noexcept { return !size(); }
    std::uint64_t load() const noexcept { return units_; }
    // Inspect one queue without changing its heap order. Equal-size groups
    // need only a linear scan. Mixed loads need ordered first-fit accounting
    // with no jumping past the head that did not fit.
    std::size_t projection(Rank watched,std::uint32_t capacity,QueuePosition& out) const {
        bool uniform=true;
        const auto ranks=std::span{entries_}.subspan(first_);
        for (const auto& rank:ranks) if (watched<rank) {
            ++out.ahead;
            out.units_ahead+=rank.units;
            uniform&=rank.units==watched.units;
        }
        if (uniform) return out.ahead/(capacity/watched.units);
        std::vector<Rank> before;
        before.reserve(out.ahead);
        for (auto rank:ranks) if (watched<rank) before.push_back(rank);
        std::sort(before.rbegin(),before.rend());
        auto remaining=capacity;
        std::size_t missed=0;
        for (auto rank:before) {
            if (rank.units>remaining) {remaining=capacity;++missed;}
            remaining-=rank.units;
        }
        return missed+(watched.units>remaining);
    }
    // Only the groups made ineligible leave a queue. Retained elements
    // keep their original priority, ready tick, and id. Reheap lazily if
    // the next departure actually has competition.
    template<class Reject,class Remove>
    void extract(Reject&& reject,Remove&& remove) {
        Index kept=0;
        for (Index i=first_;i<entries_.size();++i) {
            const auto& r=entries_[i];
            if (reject(r.slot)) {
                units_-=r.units;
                remove(r.slot);
            } else {
                if (kept!=i) entries_[kept]=r;
                ++kept;
            }
        }
        if (kept!=entries_.size()) {
            entries_.resize(kept);
            heap_=false;
        }
        first_=sorted_=0;
    }
    void push(Rank r) {
        if (r.units>UINT64_MAX-units_) throw std::overflow_error("queue load overflow");
        entries_.push_back(r);
        units_+=r.units;
        if (heap_) std::push_heap(entries_.begin(), entries_.end());
    }
    template<class F> void ordered(std::uint32_t count,F&& visit,std::uint64_t& served) {
        if (heap_ || (size()<64 && !sorted_) || units_<=count) {
            take<true>(count,visit);
            return;
        }
        // Later ranks normally follow the old tail. An earlier priority,
        // edited link or restored queue can invalidate that assumption.
        auto base=entries_.begin()+static_cast<std::ptrdiff_t>(first_);
        auto middle=entries_.begin()+static_cast<std::ptrdiff_t>(sorted_);
        const auto later=[](const Rank& a,const Rank& b) {return b<a;};
        std::sort(middle,entries_.end(),later);
        if (sorted_!=first_ && middle!=entries_.end() && later(*middle,*(middle-1)))
            std::sort(base,entries_.end(),later);
        sorted_=entries_.size();
        while (count && first_<sorted_) {
            const auto& top=entries_[first_];
            if (top.units>count) break;
            visit(top.slot);
            count-=top.units;
            units_-=top.units;
            ++first_;
            ++served;
        }
        if (first_>=size()) {
            compact();
            sorted_=entries_.size();
        }
    }
    template<bool Weighted=false,class F> void take(std::size_t count, F&& visit) {
        if constexpr (Weighted) if (sorted_) compact();
        if (count >= (Weighted ? units_ : size())) {
            for (const auto& e : entries_) visit(e.slot);
            entries_.clear();
            units_=0;
            heap_ = false;
        } else if (count) {
            if (!heap_) {
                std::make_heap(entries_.begin(), entries_.end());
                heap_ = true;
            }
            while (count) {
                // Never let a lighter load bypass the head of the queue.
                if constexpr (Weighted) {
                    const auto demand=entries_.front().units;
                    if (demand>count) break;
                    count-=demand;
                } else --count;
                std::pop_heap(entries_.begin(), entries_.end());
                units_-=entries_.back().units;
                visit(entries_.back().slot);
                entries_.pop_back();
            }
        }
    }
private:
    std::vector<Rank> entries_;
    Index first_{},sorted_{};
    void compact() {
        entries_.erase(entries_.begin(),entries_.begin()+static_cast<std::ptrdiff_t>(first_));
        first_=sorted_=0;
    }
    std::uint64_t units_=0;
    bool heap_ = false;
};
struct Lane {
    Queue queue;
    bool active = false;
};
bool admitted(Passage p, const Request& r) {
    return p.capacity>=r.units && (p.access & r.access);
}
}

struct Transit::Impl {
    Routes graph;
    std::unique_ptr<detail::ScheduledRoutes> service;
    std::uint32_t limit;
    Tick now = 0;
    std::vector<RouteProfile> profiles;
    std::vector<LinkId> frequent;
    std::uint64_t hub_limit{};
    std::vector<Journey> slots;
    std::vector<Index> free;
    TripIndex by_id;
    Queue pending;
    std::vector<Index> blocked;
    std::vector<Lane> lanes;
    std::vector<LinkId> active;
    // An uncongested hop needs no priority record. Accumulate the complete
    // demand for this tick in a compact array, then admit or enqueue.
    // Any resident queue forces a full arbitration, even if space remains.
    static constexpr std::uint64_t contested=std::uint64_t{UINT32_MAX}+1;
    std::vector<std::uint64_t> demand;
    std::vector<Index> staged;
    bool batched=false;
    std::uint64_t table_hits{};
    bool share=false;
    std::uint64_t shared=0;
    bool ordered=false;
    std::uint64_t ranked=0;
    // Reuse the short street buckets across ticks. Distant deadlines remain
    // sparse, even for the largest 32-bit edge duration. A restored journey
    // due right now and one exactly eight ticks away must not share a bucket.
    static constexpr unsigned wheel=8;
    static_assert(std::has_single_bit(wheel) && wheel<=16);
    using Bucket=std::vector<Index>;
    std::array<Bucket,wheel> street;
    unsigned occupied=0;
    std::map<Tick,Bucket> distant;
    static unsigned offset(Tick t) noexcept { return static_cast<unsigned>(t)&(wheel-1); }
    Bucket& due_at(Tick due) {
        if (due-now>=wheel) return distant[due];
        const auto k=offset(due);
        occupied|=1u<<k;
        return street[k];
    }
    Tick first_exit() const noexcept {
        auto first=distant.empty()?UINT64_MAX:distant.begin()->first;
        if (!occupied) return first;
        const auto bits=(occupied|(occupied<<wheel))>>offset(now);
        return std::min(first,now+static_cast<unsigned>(std::countr_zero(bits)));
    }
    void promote() {
        // skip_to() may have advanced several ticks. Promote before taking
        // any new decisions so equal deadlines always have one bucket.
        while (!distant.empty()) {
            auto it=distant.begin();
            if (it->first-now>=wheel) return;
            const auto k=offset(it->first);
            occupied|=1u<<k;
            street[k].swap(it->second);
            distant.erase(it);
        }
    }
    std::vector<Index> reusable;
    std::size_t moving = 0, hint=0;
    void reserve_capacity(std::size_t n) {
        if (n<=hint) return;
        slots.reserve(n);
        staged.reserve(n);
        free.reserve(n);
        reusable.reserve(n);
        pending.reserve(n);
        by_id.suggest_range(n);
        hint=n;
    }
    std::vector<Arrival> arrivals;

    Impl(std::uint32_t nodes, std::vector<Link> links, std::uint32_t cache_limit)
        : graph(nodes, std::move(links), cache_limit), limit(cache_limit),
          lanes(graph.links().size()),demand(lanes.size()) {}

    void set_timetable(Timetable table) {
        if (table==Timetable{}) {service.reset();return;}
        service=std::make_unique<detail::ScheduledRoutes>(graph,std::move(table),limit);
    }
    std::optional<Tick> departure(LinkId id,Tick start,std::size_t skip=0) const {
        if (id>=lanes.size()) throw std::out_of_range("departure link");
        if (!graph.links()[id].passage.capacity) return std::nullopt;
        if (service) return service->slot(id,start,skip);
        if (skip>UINT64_MAX-start) return std::nullopt;
        return start+skip;
    }
    Rank rank(Index i) const {
        auto& j = slots[i];
        return {j.request.priority, j.request.units, j.ready, j.request.id, i};
    }
    void replan(Index i) {
        auto& j = slots[i];
        j.stage = Stage::pending;
        j.link = no_link;
        j.entered = j.due = 0;
        pending.push(rank(i));
    }
    void reconsider(LinkId id,Passage before,Passage after) {
        if (after.capacity<before.capacity || (before.access & ~after.access)) {
            lanes[id].queue.extract(
                [&](Index i) {return !admitted(after,slots[i].request);},
                [&](Index i) {replan(i);});
        }
        if (after.capacity && (after.capacity>before.capacity || (after.access & ~before.access))) {
            std::size_t retained=0;
            for (auto i:blocked) {
                const auto& r=slots[i].request;
                if (!admitted(before,r) && admitted(after,r)) replan(i);
                else blocked[retained++]=i;
            }
            blocked.resize(retained);
        }
    }
    void swap_routes(Impl& next) noexcept {
        std::swap(graph,next.graph);
        service.swap(next.service);
        std::swap(limit,next.limit);
        profiles.swap(next.profiles);
        frequent.swap(next.frequent);
        std::swap(hub_limit,next.hub_limit);
    }
    void queue(Index i, LinkId id) {
        auto& lane = lanes[id];
        demand[id]=contested;
        if (!lane.active) {
            lane.active = true;
            active.push_back(id);
        }
        auto& j = slots[i];
        j.stage = Stage::queued;
        j.link = id;
        lane.queue.push(rank(i));
    }
    bool request_valid(const Request& r) const {
        return r.origin < graph.nodes() && r.destination < graph.nodes()
            && r.access && r.units && !by_id.contains(r.id);
    }
    void insert(Journey j) {
        Index i = slots.size();
        if (free.empty()) slots.push_back(j);
        else {
            i = free.back();
            free.pop_back();
            slots[i] = j;
        }
        by_id.emplace(j.request.id, i);
        switch (j.stage) {
            case Stage::moving: due_at(j.due).push_back(i); ++moving; break;
            case Stage::pending: replan(i); break;
            case Stage::queued: queue(i, j.link); break;
            case Stage::blocked: blocked.push_back(i); break;
        }
    }
    void copy_into(std::vector<Journey>& out) const {
        out.clear();
        out.reserve(by_id.size());
        if (by_id.size() >= slots.size()/4) {
            for (const auto& j : slots)
                if (j.request.access) out.push_back(j);
        } else {
            by_id.visit([&](Index i) { out.push_back(slots[i]); });
        }
    }
    void finish(Index i) {
        const auto& j = slots[i];
        arrivals.push_back({j.request.id, j.start, now, j.waited, j.hops});
        by_id.erase(j.request.id);
        // Live requests always have a nonzero mask. Marking the slot here
        // permits a linear capture without probing a hash table per entry.
        slots[i].request.access = 0;
        free.push_back(i);
    }
    void decide(Index i) {
        auto& j = slots[i];
        if (j.node == j.request.destination) {
            j.waited += now - j.ready;
            finish(i);
            return;
        }
        const auto& r=j.request;
        const auto next=service && service->timed()?
            service->plan(j.node,r.destination,now,{r.access,r.units}).via:
            graph.first_link(j.node,r.destination,r.access,r.units);
        if (next!=no_link) {
            staged.push_back(i);
            demand[next]=std::min(contested,demand[next]+j.request.units);
            j.link=next;
        } else {
            j.stage = Stage::blocked;
            blocked.push_back(i);
        }
    }
    // A cache with exactly one entry. Its whole lifetime is strictly
    // inside the decision phase, after edits and before arbitration.
    // Compare routing inputs, never passengers' rank, age or capacity
    // entitlement. Each of those remains attached to its original slot.
    void cohort(const Bucket& group,std::span<const Link> links) {
        NodeId start=UINT32_MAX,destination=UINT32_MAX;
        std::uint32_t access=0,units=0;
        LinkId next=no_link;
        std::uint64_t saved=0;
        for (auto i:group) {
            auto& j=slots[i];
            const auto node=links[j.link].to;
            j.node=node;
            j.ready=now;
            const auto& r=j.request;
            if (node==r.destination) {finish(i);continue;}
            if (node==start && r.destination==destination && r.access==access && r.units==units)
                ++saved;
            else {
                start=node;
                destination=r.destination;
                access=r.access;
                units=r.units;
                next=graph.first_link(node,destination,access,units);
            }
            j.link=next;
            j.entered=j.due=0;
            if (next==no_link) {
                j.stage=Stage::blocked;
                blocked.push_back(i);
            } else {
                staged.push_back(i);
                demand[next]=std::min(contested,demand[next]+units);
            }
        }
        shared+=saved;
    }
    // One frontier entry can stand for journeys with the same motion and
    // routing inputs. Hop differences, start, accrued wait and requests (including
    // individual priorities) remain private to each member. A queue,
    // block or arrival splits them before arbitration or publication.
    struct Packs {
        struct Member { Index next=SIZE_MAX,count=1; Tick hop_delta{}; };
        struct Recent { Tick tick=UINT64_MAX;Index head{}; };
        static constexpr Index capacity=1u<<14;
        std::vector<Recent> recent;
        bool splice{};
        std::vector<Member> members;
        std::uint64_t saved{};
        // A snapshot, find or graph exchange needs concrete Journey
        // records. Concurrent readers may share the first materialization
        // but never see a partially written record. Mutations are exclusive.
        enum State : unsigned { ready, stale, writing };
        std::atomic<unsigned> state{ready};
        template<class F> void each(Index i,F&& visit) const {
            for (auto j=members[i].next;j!=SIZE_MAX;j=members[j].next) visit(j);
        }
        static void copy_motion(const Journey& a,Journey& b,Tick delta) noexcept {
            b.node=a.node;
            b.link=a.link;
            b.ready=a.ready;
            b.entered=a.entered;
            b.due=a.due;
            b.hops=a.hops+delta;
        }
        template<class F> void separate(Index i,std::vector<Journey>& trips,F&& visit) {
            auto j=members[i].next;
            members[i]={};
            while (j!=SIZE_MAX) {
                const auto next=members[j].next;
                copy_motion(trips[i],trips[j],members[j].hop_delta);
                members[j]={};
                visit(j);
                j=next;
            }
        }
        // Same link and entry time imply the same node and exit. Compare
        // readiness so the current moving state is also identical. Each
        // later direct hop starts with zero new wait. On the first delay
        // or decision-budget constraint the group is split.
        bool join(Index i,const Journey& j,Index front,const Journey& a) noexcept {
            if (a.link!=j.link || a.ready!=j.ready || a.entered!=j.entered ||
                a.request.destination!=j.request.destination || a.request.units!=j.request.units ||
                a.request.access!=j.request.access || members[front].count>UINT32_MAX-members[i].count) return false;
            auto& leader=members[front];
            // Always attach to the live leader already in the bucket.
            // A bounded walk re-bases every incoming member exactly once.
            const auto diff=j.hops-a.hops;
            members[i].hop_delta=diff;
            auto tail=i;
            while (members[tail].next!=SIZE_MAX) {
                tail=members[tail].next;
                members[tail].hop_delta+=diff;
            }
            members[tail].next=leader.next;
            leader.next=i;
            leader.count+=members[i].count;
            return true;
        }
    };
    std::unique_ptr<Packs> packs;
    template<class F> void buckets(F&& use) {
        for (auto& group:street) if (!group.empty()) use(group);
        for (auto& entry:distant) use(entry.second);
    }
    void materialize() noexcept {
        if (!packs || packs->state.load(std::memory_order_acquire)==Packs::ready) return;
        auto& state=packs->state;
        unsigned expected=Packs::stale;
        if (state.compare_exchange_strong(expected,Packs::writing,std::memory_order_acquire)) {
            buckets([&](const Bucket& group) {
                for (auto i:group) packs->each(i,[&](Index j) {Packs::copy_motion(slots[i],slots[j],packs->members[j].hop_delta);});
            });
            state.store(Packs::ready,std::memory_order_release);
            state.notify_all();
        } else if (expected==Packs::writing) state.wait(Packs::writing,std::memory_order_acquire);
    }
    void expand() {
        // Reserve first, so a failed allocation leaves the schedule valid.
        buckets([&](Bucket& group) {
            Index n=0;
            for (auto i:group) n+=packs->members[i].count;
            group.reserve(n);
        });
        buckets([&](Bucket& group) {
            const auto size=group.size();
            for (Index k=0;k<size;++k)
                packs->separate(group[k],slots,[&](Index j) {group.push_back(j);});
        });
        packs->state.store(Packs::ready,std::memory_order_relaxed);
    }
    template<bool direct> void grouped(const Bucket& group,std::span<const Link> links,
                                         detail::DirectionCursor cursor) {
        Index read=16;
        for (auto i:group) {
            if constexpr (direct) if (read<group.size()) {
                const auto& soon=slots[group[read++]];
                cursor.hint(links[soon.link].to,soon.request.destination);
            }
            auto& j=slots[i];
            const auto node=links[j.link].to;
            j.node=node;
            j.ready=now;
            const auto& r=j.request;
            const auto extra=packs->members[i].count-1;
            moving-=extra;
            if (node==r.destination) {
                packs->separate(i,slots,[&](Index k){finish(k);});
                finish(i);
                continue;
            }
            const auto next=[&]{
                if constexpr (direct) if (cursor.table->profile==RouteProfile{r.access,r.units})
                    if (auto via=cursor.table->get(node,r.destination)) {
                        ++*cursor.hits;
                        ++table_hits;
                        return *via;
                    }
                return graph.first_link(node,r.destination,r.access,r.units);
            }();
            j.link=next;
            j.entered=j.due=0;
            if (next==no_link) {
                auto block=[&](Index k){slots[k].stage=Stage::blocked;blocked.push_back(k);};
                packs->separate(i,slots,block);
                block(i);
            } else {
                staged.push_back(i);
                const auto total=std::uint64_t{r.units}*(extra+1);
                // At most UINT32_MAX members of at most UINT32_MAX units.
                demand[next]=std::min(contested,demand[next]+total);
                packs->saved+=extra;
            }
        }
    }
    void advance(std::uint32_t budget,bool merge) {
        if (!distant.empty()) promote();
        const auto at=offset(now);
        auto& group=street[at];
        auto drain=[&] { pending.take(budget,[&](Index i) {decide(i);}); };
        if (group.empty()) {
            drain();
            return;
        }
        // Skip building a second copy of the entire arrival cohort when
        // every first-hop decision fits. Admission is still deferred until
        // all queues have been populated. A constrained tick uses one heap.
        const bool direct = pending.size()<=budget && group.size()<=budget-pending.size();
        if (direct) drain();
        moving -= group.size();
        const auto links=graph.links();
        if (merge) {
            const auto cursor=batched?graph.direct_table():detail::DirectionCursor{};
            if (cursor.table) grouped<true>(group,links,cursor);
            else grouped<false>(group,links,{});
        }
        else if (share && direct && (!service || !service->timed())) cohort(group,links);
        else for (auto i : group) {
            auto& j = slots[i];
            j.node = links[j.link].to;
            j.ready = now;
            if (j.node == j.request.destination) finish(i);
            else if (direct) {
                j.link=no_link;
                j.entered=j.due=0;
                decide(i);
            } else replan(i);
        }
        if (!direct) drain();
        occupied&=~(1u<<at);
        group.clear();
        // A large wave usually advances one intersection per tick. Retain
        // just one oversized scratch block instead of eight copies of a peak.
        if (group.capacity()>512) {
            if (group.capacity()>reusable.capacity()) reusable.swap(group);
            Bucket{}.swap(group);
        }
    }
    template<bool trace,bool filter=false,bool merge=false>
    void release(std::vector<Admission>* admissions,std::span<const std::uint8_t> mask={}) {
        std::size_t size = 0;
        const auto links=graph.links();
        // Most streets take one tick. Keep the last bucket hot even on
        // graphs with different durations. Bucket references remain stable.
        Tick last=0;
        std::vector<Index>* bucket=nullptr;
        auto admit=[&](Index i,Journey& j,Tick due) {
            if (last!=due) {
                bucket=&due_at(due);
                if (due==now+1 && bucket->empty() && reusable.capacity()>bucket->capacity())
                    bucket->swap(reusable);
                last=due;
            }
            j.stage=Stage::moving;
            j.entered=now;
            j.due=due;
            if constexpr (trace) {
                const Admission record{j.request.id,j.link,j.request.units,now,due};
                auto record_admissions=[&] {
                    admissions->push_back(record);
                    if constexpr (merge) packs->each(i,[&](Index k) {
                        admissions->push_back({slots[k].request.id,j.link,j.request.units,now,due});
                    });
                };
                if constexpr (filter) {
                    if (mask[j.link]) record_admissions();
                } else record_admissions();
            }
            j.waited+=now-j.ready;
            ++j.hops;
            if constexpr (merge) {
                moving+=packs->members[i].count;
                if (!packs->recent.empty()) {
                    // Hash collisions merely lose sharing opportunities.
                    // Only a live head is remembered through this phase.
                    auto& last_move=packs->recent[((j.link*257u)^j.request.destination)&(Packs::capacity-1)];
                    if (last_move.tick==now && packs->members[i].count<=(packs->splice?32u:1u) &&
                        packs->join(i,j,last_move.head,slots[last_move.head])) return;
                    last_move={now,i};
                } else if (j.start==now && j.hops==1 && !bucket->empty() &&
                    packs->join(i,j,bucket->back(),slots[bucket->back()])) return;
            } else ++moving;
            bucket->push_back(i);
        };
        // Decisions are complete before changing any counters. The first
        // direct admission clears its lane's demand, so subsequent members
        // of this same cohort also take the direct path. Both classes
        // preserve the same capacity and no-bypass semantics.
        for (auto i:staged) {
            auto& j=slots[i];
            const auto edge=j.link;
            const auto& pass=links[edge].passage;
            if (demand[edge]<=pass.capacity && (!service || service->open(edge,now))) {
                demand[edge]=0;
                admit(i,j,now+pass.ticks);
            } else {
                if constexpr (merge) packs->separate(i,slots,[&](Index k){queue(k,edge);});
                queue(i,edge);
            }
        }
        staged.clear();
        for (auto edge:active) {
            auto& lane=lanes[edge];
            const auto p=links[edge].passage;
            if (p.capacity && !lane.queue.empty() && (!service || service->open(edge,now))) {
                const auto due=now+p.ticks;
                auto release_head=[&](Index i){admit(i,slots[i],due);};
                if (ordered) lane.queue.ordered(p.capacity,release_head,ranked);
                else lane.queue.take<true>(p.capacity,release_head);
            }
            lane.active=!lane.queue.empty();
            if (lane.active) active[size++]=edge;
            else demand[edge]=0;
        }
        active.resize(size);
    }

    bool valid(const Journey& j) {
        return !by_id.contains(j.request.id) && detail::valid_journey(graph,now,j);
    }
};

Transit::Transit(std::uint32_t n, std::vector<Link> links, std::uint32_t limit)
    : impl_(std::make_unique<Impl>(n, std::move(links), limit)) {}
Transit::~Transit() = default;
Transit::Transit(Transit&&) noexcept = default;
Transit& Transit::operator=(Transit&&) noexcept = default;
void Transit::reserve_capacity(std::size_t n) { impl_->reserve_capacity(n); }
void Transit::prefer_shared_decisions(bool enabled) noexcept {impl_->share=enabled;}
void Transit::prefer_batched_directions(bool enabled) noexcept {impl_->batched=enabled;}
std::uint64_t Transit::batched_directions() const noexcept {return impl_->table_hits;}
std::uint64_t Transit::shared_decisions() const noexcept {return impl_->shared;}
void Transit::prefer_packed_moves(MovePacking mode) {
    if (mode<MovePacking::disabled || mode>MovePacking::combine)
        throw std::invalid_argument("unknown move packing mode");
    const bool enable=mode!=MovePacking::disabled;
    auto& p=*impl_;
    if (enable && !p.packs) {
        auto packs=std::make_unique<Impl::Packs>();
        packs->members.reserve(p.hint);
        packs->members.resize(p.slots.size());
        p.packs=std::move(packs);
    } else if (!enable && p.packs) {
        p.expand();
        p.packs.reset();
    }
    if (enable) {
        p.packs->recent.resize(mode>=MovePacking::converge?Impl::Packs::capacity:0);
        p.packs->splice=mode==MovePacking::combine;
    }
}
std::uint64_t Transit::packed_moves() const noexcept {return impl_->packs?impl_->packs->saved:0;}
void Transit::prefer_ordered_queues(bool enabled) noexcept {impl_->ordered=enabled;}
std::uint64_t Transit::ordered_releases() const noexcept {return impl_->ranked;}
Tick Transit::now() const noexcept { return impl_->now; }
Tick Transit::next_action() const noexcept {
    const auto& p=*impl_;
    if (!p.pending.empty()) return p.now;
    auto next=p.first_exit();
    if (next==p.now) return next;
    for (auto edge:p.active) {
        // An edit can empty a queue before release() compacts the active list.
        if (p.lanes[edge].queue.empty()) continue;
        if (!p.service) return p.now;
        if (auto at=p.service->slot(edge,p.now,0)) {
            if (*at==p.now) return p.now;
            next=std::min(next,*at);
        }
    }
    return next;
}
bool Transit::skip_to(Tick at) noexcept {
    auto& p=*impl_;
    if (at==p.now) return true;
    if (at<p.now || at>UINT64_MAX-UINT32_MAX+1 || at>next_action()) return false;
    p.arrivals.clear();
    p.now=at;
    return true;
}
const Routes& Transit::network() const noexcept { return impl_->graph; }
bool Transit::prepare_regions(std::span<const NodeId> sizes,std::span<const RouteProfile> profiles,
                              RegionOptions options,Executor* workers) {
    return impl_->graph.prepare_regions(sizes,profiles,options,workers);
}
bool Transit::prepare_routes(std::uint32_t mask, std::span<const LinkId> frequent) {
    if (!mask) return false;
    const RouteProfile profile{mask,1};
    return prepare_profiles({&profile,1},frequent);
}
bool Transit::prepare_profiles(std::span<const RouteProfile> profiles,std::span<const LinkId> frequent) {
    if (!impl_->graph.prepare_profiles(profiles,frequent)) return false;
    impl_->frequent.assign(frequent.begin(),frequent.end());
    impl_->profiles.assign(profiles.begin(),profiles.end());
    if (!impl_->graph.stats().hub_profiles) impl_->hub_limit=0;
    return true;
}
bool Transit::set_directions(std::span<const DirectionTable> tables) {
    return impl_->graph.set_directions(tables);
}
bool Transit::prepare_hubs(std::uint64_t bytes) {
    if (!impl_->graph.prepare_hubs(bytes)) return false;
    impl_->hub_limit=bytes;
    return true;
}
Hop Transit::route(NodeId from,NodeId to,RouteProfile profile) {
    return impl_->graph.next(from,to,profile.access,profile.units);
}
void Transit::set_timetable(Timetable table) { impl_->set_timetable(std::move(table)); }
const Timetable& Transit::timetable() const noexcept {
    static const Timetable none;
    return impl_->service?impl_->service->table():none;
}
ServiceStats Transit::service_stats() const noexcept {
    return impl_->service?impl_->service->stats():ServiceStats{};
}
Hop Transit::plan(NodeId from,NodeId to,Tick start,RouteProfile profile) {
    auto& service=impl_->service;
    if (service && service->timed()) return service->plan(from,to,start,profile);
    return route(from,to,profile);
}
std::optional<Tick> Transit::next_departure(LinkId id,Tick start) const {
    return impl_->departure(id,start);
}
std::optional<QueuePosition> Transit::queue_position(TripId id) const {
    const auto& p=*impl_;
    auto i=p.by_id.lookup(id);
    if (i==SIZE_MAX || p.slots[i].stage!=Stage::queued) return std::nullopt;
    auto edge=p.slots[i].link;
    QueuePosition result{edge,0,0,p.departure(edge,p.now),{}};
    auto capacity=p.graph.links()[edge].passage.capacity;
    auto missed=p.lanes[edge].queue.projection(p.rank(i),capacity,result);
    result.entry=p.departure(edge,p.now,missed);
    return result;
}
Traffic Transit::counts() const noexcept {
    auto& p = *impl_;
    return {p.pending.size(), p.by_id.size() - p.pending.size() - p.blocked.size() - p.moving,
        p.moving, p.blocked.size()};
}
std::size_t Transit::queue_size(LinkId id) const { return impl_->lanes.at(id).queue.size(); }
std::uint64_t Transit::queue_load(LinkId id) const { return impl_->lanes.at(id).queue.load(); }
const Journey* Transit::find(TripId id) const noexcept {
    impl_->materialize();
    const auto& p = *impl_;
    const auto slot=p.by_id.lookup(id);
    return slot==SIZE_MAX?nullptr:&p.slots[slot];
}

bool Transit::submit(Request r) {
    auto& p = *impl_;
    if (!p.request_valid(r)) return false;
    p.insert({r, r.origin, Stage::pending, no_link, p.now, p.now, 0, 0, 0, 0});
    return true;
}

void Transit::change(LinkId id, Passage passage) {
    auto& p = *impl_;
    if (id>=p.lanes.size()) throw std::out_of_range("link");
    auto before=p.graph.links()[id].passage;
    p.graph.change(id,passage);
    if (p.service && before!=passage) p.service->invalidate(p.graph);
    p.reconsider(id,before,passage);
}

std::size_t Transit::revise(LinkId id,Passage passage,Transit* extension,
                            std::span<const std::uint8_t> affected) {
    auto& p=*impl_;
    const auto before=p.pending.size();
    // No active-trip scan. Stage any allocation before detaching queues.
    std::size_t reserve=before+p.blocked.size();
    for (auto edge:p.active)
        if (affected[p.graph.links()[edge].from]) reserve+=p.lanes[edge].queue.size();
    p.pending.reserve(reserve);
    if (extension) {
        auto& next=*extension->impl_;
        for (std::size_t i=0;i<p.lanes.size();++i) {
            next.lanes[i]=std::move(p.lanes[i]);
            next.demand[i]=p.demand[i];
        }
        p.swap_routes(next);
        p.lanes.swap(next.lanes);
        p.demand.swap(next.demand);
    } else p.graph.change(id,passage);
    for (auto edge:p.active) if (affected[p.graph.links()[edge].from])
        p.lanes[edge].queue.extract([](Index){return true;},[&](Index i){p.replan(i);});
    std::size_t keep=0;
    for (auto i:p.blocked) {
        if (affected[p.slots[i].node]) p.replan(i);
        else p.blocked[keep++]=i;
    }
    p.blocked.resize(keep);
    return p.pending.size()-before;
}

bool Transit::exchange_passages(Transit& prepared) {
    if (this==&prepared || !impl_ || !prepared.impl_) return false;
    auto& p=*impl_;
    auto& next=*prepared.impl_;
    if (next.now || next.by_id.size() || next.graph.nodes()!=p.graph.nodes()) return false;
    const auto before=p.graph.links(),after=next.graph.links();
    if (before.size()!=after.size()) return false;
    for (LinkId i=0;i<before.size();++i)
        if (before[i].from!=after[i].from || before[i].to!=after[i].to) return false;
    // Even if every idle trip must replan, stage changes and ranking
    // records cannot overflow or allocate once the exchange begins.
    const auto idle=p.by_id.size()-p.moving;
    if (idle>UINT64_MAX/UINT32_MAX) {
        bool valid=true;
        std::uint64_t load=0;
        p.by_id.visit([&](Index i) {
            const auto& j=p.slots[i];
            if (j.stage==Stage::moving) return;
            if (j.request.units>UINT64_MAX-load) valid=false;
            else load+=j.request.units;
        });
        if (!valid) return false;
    }
    p.pending.reserve(idle);
    for (LinkId i=0;i<before.size();++i)
        if (before[i].passage!=after[i].passage)
            p.reconsider(i,before[i].passage,after[i].passage);
    p.swap_routes(next);
    return true;
}

bool Transit::exchange_network(Transit& prepared,std::span<const LinkId> continuation) {
    if (this==&prepared || !impl_ || !prepared.impl_) return false;
    auto& p=*impl_;
    auto& next=*prepared.impl_;
    if (next.now || next.by_id.size() || next.graph.nodes()<p.graph.nodes()) return false;
    const auto before=p.graph.links(),after=next.graph.links();
    auto matches=[&](LinkId a,LinkId b) {
        return b<after.size() && before[a].from==after[b].from && before[a].to==after[b].to;
    };
    if (!continuation.empty()) {
        if (continuation.size()!=before.size()) return false;
        for (LinkId i=0;i<before.size();++i)
            if (continuation[i]!=no_link && !matches(i,continuation[i])) return false;
    }
    p.materialize();
    // Validate occupied continuations, also for a zero-cost identity map.
    // The replacement may be closed and may have a different duration:
    // admission already committed the exit tick before the graph changed.
    bool valid=true;
    std::uint64_t load=0;
    p.by_id.visit([&](Index i) {
        const auto& j=p.slots[i];
        if (j.stage==Stage::moving) {
            valid&=continuation.empty()?matches(j.link,j.link):continuation[j.link]!=no_link;
        } else {
            if (j.request.units>UINT64_MAX-load) valid=false;
            else load+=j.request.units;
        }
    });
    if (!valid) return false;

    // Reserve before committing. Reuse the active records, id index and
    // exit calendar in place. No route search or fresh graph on this path.
    p.pending.reserve(p.by_id.size()-p.moving);
    p.by_id.visit([&](Index i) {
        auto& j=p.slots[i];
        if (j.stage==Stage::moving) {
            if (!continuation.empty()) j.link=continuation[j.link];
        } else if (j.stage!=Stage::pending) p.replan(i);
    });
    for (auto id:p.active) {
        p.lanes[id].queue.clear();
        p.lanes[id].active=false;
        p.demand[id]=0;
    }
    p.active.clear();
    p.blocked.clear();
    p.arrivals.clear();
    p.swap_routes(next);
    p.lanes.swap(next.lanes);
    p.demand.swap(next.demand);
    return true;
}

std::span<const Arrival> Transit::step(std::uint32_t budget,std::vector<Admission>* admissions,
                                      std::span<const std::uint8_t> filter) {
    auto& p = *impl_;
    if (!filter.empty() && (!admissions || filter.size()!=p.graph.links().size()))
        throw std::invalid_argument("invalid admission filter");
    // Every legal positive 32-bit travel time must have a representable exit.
    if (p.now > UINT64_MAX - UINT32_MAX) throw std::overflow_error("transit time exhausted");
    p.arrivals.clear();
    const bool merge=p.packs && !p.service && p.pending.size()<=budget && p.moving<=budget-p.pending.size();
    if (p.packs) {
        p.packs->members.resize(p.slots.size());
        if (!merge) p.expand();
    }
    p.advance(budget,merge);
    if (admissions) {
        admissions->clear();
        if (merge) {
            if (filter.empty()) p.release<true,false,true>(admissions);
            else p.release<true,true,true>(admissions,filter);
        } else if (filter.empty()) p.release<true>(admissions);
        else p.release<true,true>(admissions,filter);
        std::sort(admissions->begin(),admissions->end(),[](const auto& a,const auto& b) {
            return a.id<b.id;
        });
    } else if (merge) p.release<false,false,true>(nullptr);
    else p.release<false>(nullptr);
    if (merge) p.packs->state.store(Impl::Packs::stale,std::memory_order_release);
    std::sort(p.arrivals.begin(), p.arrivals.end(), [](const auto& a, const auto& b) {
        return a.id < b.id;
    });
    ++p.now;
    return p.arrivals;
}

Transit::Frozen Transit::freeze() const {
    Frozen result;
    freeze_into(result);
    return result;
}
void Transit::freeze_into(Frozen& result) const {
    impl_->materialize();
    const auto& p = *impl_;
    auto& state=result.data_;
    state.now=p.now;
    state.nodes=p.graph.nodes();
    state.timetable=timetable();
    result.links_=p.graph.freeze_links();
    p.copy_into(state.journeys);
}
void Transit::copy_journeys(std::vector<Journey>& out) const {
    impl_->materialize();
    if (impl_->by_id.ordered_scan()) {
        out.clear();
        out.reserve(impl_->by_id.size());
        impl_->by_id.visit([&](Index i) { out.push_back(impl_->slots[i]); });
        return;
    }
    impl_->copy_into(out);
    std::sort(out.begin(),out.end(),[](const Journey& a,const Journey& b) {
        return a.request.id<b.request.id;
    });
}
void Transit::journey_refs(std::vector<const Journey*>& out) const {
    impl_->materialize();
    const auto& p=*impl_;
    out.clear();
    out.reserve(p.by_id.size());
    if (p.by_id.ordered_scan()) {
        p.by_id.visit([&](Index i) {out.push_back(&p.slots[i]);});
        return;
    }
    if (p.by_id.size()>=p.slots.size()/4) {
        for (const auto& j:p.slots) if (j.request.access) out.push_back(&j);
    } else p.by_id.visit([&](Index i) {out.push_back(&p.slots[i]);});
    std::sort(out.begin(),out.end(),[](const Journey* a,const Journey* b) {
        return a->request.id<b->request.id;
    });
}
TransitState Transit::snapshot() const { return freeze().snapshot(); }
TransitState Transit::Frozen::snapshot() const & { return Frozen(*this).snapshot(); }
TransitState Transit::Frozen::snapshot() && {
    if (links_ && *links_) {
        data_.links=links_->read();
        links_.reset();
    }
    std::sort(data_.journeys.begin(), data_.journeys.end(), [](auto& a, auto& b) {
        return a.request.id < b.request.id;
    });
    return std::move(data_);
}

bool Transit::restore(TransitState state) {
    if (state.now > UINT64_MAX - UINT32_MAX + 1) return false;
    try {
        auto next = std::make_unique<Impl>(state.nodes, std::move(state.links), impl_->limit);
        next->graph.inherit_directions(impl_->graph);
        next->reserve_capacity(impl_->hint);
        next->share=impl_->share;
        next->batched=impl_->batched;
        next->ordered=impl_->ordered;
        next->slots.reserve(state.journeys.size());
        next->now = state.now;
        next->set_timetable(std::move(state.timetable));
        if (!impl_->profiles.empty() && impl_->graph.nodes() == state.nodes &&
                impl_->graph.links().size() == next->graph.links().size() &&
                next->graph.prepare_profiles(impl_->profiles,impl_->frequent)) {
            next->profiles = impl_->profiles;
            next->frequent = impl_->frequent;
            if (impl_->hub_limit && next->graph.prepare_hubs(impl_->hub_limit))
                next->hub_limit=impl_->hub_limit;
        }
        for (auto& j : state.journeys) {
            if (!next->valid(j)) return false;
            next->insert(j);
        }
        if (impl_->packs) {
            next->packs=std::make_unique<Impl::Packs>();
            next->packs->members.resize(next->slots.size());
            next->packs->recent.resize(impl_->packs->recent.size());
            next->packs->splice=impl_->packs->splice;
        }
        impl_ = std::move(next);
        return true;
    } catch (const std::invalid_argument&) { return false; }
      catch (const std::out_of_range&) { return false; }
}
} // namespace meridian
