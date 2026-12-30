#include <meridian/access_flow.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <optional>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace meridian::planet {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U32 none=UINT32_MAX;
constexpr U64 last_clock=UINT64_MAX-1;
constexpr U32 wheel=32;
struct Line {
    VisitId first=none,last=none;
    U32 count{},position=none;
};

// Sorted delivery of simultaneous events. Sparse batches touch only the
// occupied words, dense batches scan one bit per possible visitor. Pending
// joins and completed services use the same scratch in separate phases.
struct OrderedBatch {
    std::vector<U64> bits;
    std::vector<U32> words;
    void reserve(U32 slots) {
        const auto n=slots?1+(slots-1)/64:0;
        words.reserve(n);
        bits.resize(n);
    }
    void add(U32 id) {
        auto& b=bits[id/64];
        if (!b) words.push_back(id/64);
        b|=U64{1}<<(id%64);
    }
    template<class F> void drain(F consume) {
        if (words.empty()) return;
        auto visit=[&](U32 i) {
            auto b=bits[i];
            bits[i]=0;
            while (b) {
                const auto index=static_cast<U32>(std::countr_zero(b));
                consume(i*64+index);
                b&=b-1;
            }
        };
        if (words.size()>bits.size()/16) {
            for (U32 i=0;i<bits.size();++i) if (bits[i]) visit(i);
        } else {
            std::sort(words.begin(),words.end());
            for (auto i:words) visit(i);
        }
        words.clear();
    }
};
template<class T> U64 bytes(const std::vector<T>& v) noexcept {
    return v.capacity()*sizeof(T);
}
// The identity token is shared by value, never by a reference into a
// world. An obsolete plan keeps its old token alive, so address reuse and
// edit-then-undo cannot make a stale result current again.
struct FieldVersion {};
using Revision=std::shared_ptr<const FieldVersion>;
bool patch(AccessMap& field,std::vector<U32>& quota,std::span<const FlowEdit> edits) {
    if (edits.size()>quota.size()) return false;
    std::vector<TravelEdit> travel;
    travel.reserve(edits.size());
    for (const auto& e:edits) {
        const auto i=e.travel.index;
        if (i>=quota.size() || e.before_quota!=quota[i]) return false;
        travel.push_back(e.travel);
    }
    if (!field.apply(travel)) return false;
    for (const auto& e:edits) quota[e.travel.index]=e.after_quota;
    return true;
}
} // namespace

struct FlowPreparation::Impl {
    Lattice grid;
    std::vector<TravelCell> base;
    std::vector<U32> quota;
    std::optional<AccessMap> field;
    std::vector<FlowEdit> edits;
    Revision source,next;
    Impl(const AccessMap& origin,const std::vector<U32>& limits,Revision stamp)
        :grid(origin.grid()),base(origin.cells().begin(),origin.cells().end()),quota(limits),
         source(std::move(stamp)) {}
};
FlowPreparation::FlowPreparation(std::unique_ptr<Impl> candidate) noexcept
    :impl_(std::move(candidate)) {}
FlowPreparation::~FlowPreparation()=default;
FlowPreparation::FlowPreparation(FlowPreparation&&) noexcept=default;
FlowPreparation& FlowPreparation::operator=(FlowPreparation&&) noexcept=default;
bool FlowPreparation::prepared() const noexcept {return impl_ && impl_->next;}
U64 FlowPreparation::storage_bytes() const noexcept {
    if (!impl_) return 0;
    const auto& b=*impl_;
    return bytes(b.base)+bytes(b.quota)+bytes(b.edits)+(b.field?b.field->storage_bytes():0);
}
void FlowPreparation::warm() {
    if (!impl_ || prepared()) return;
    auto& b=*impl_;
    if (!b.field) {
        b.field.emplace(b.grid,b.base);
        std::vector<TravelCell>{}.swap(b.base);
    } else if (!b.edits.empty()) {
        if (!patch(*b.field,b.quota,b.edits))
            throw std::logic_error("retired access field out of sync");
        b.edits.clear();
    }
}
bool FlowPreparation::prepare(std::span<const FlowEdit> edits) {
    if (!impl_ || prepared() || edits.size()>impl_->grid.size()) return false;
    warm();
    auto& b=*impl_;
    auto token=std::make_shared<const FieldVersion>();
    std::vector<FlowEdit> copy(edits.begin(),edits.end());
    if (!patch(*b.field,b.quota,edits)) return false;
    b.edits=std::move(copy);
    b.next=std::move(token);
    return true;
}

struct AccessFlow::Impl {
    Revision version;
    AccessMap field;
    std::vector<U32> quota;
    std::vector<Line> lines;
    std::vector<CellIndex> active;
    std::vector<Visit> visits;
    // A visitor can belong to one list only, either one cell or one exit
    // time. Intrusive links avoid per-hop nodes and per-cell allocations.
    std::vector<VisitId> links;
    OrderedBatch batch;
    AccessTraffic counts;
    U64 time=0;
    std::array<VisitId,wheel> exits;
    U32 occupied=0;
    std::vector<VisitId> far;
    std::vector<Served> done;

    Impl(Lattice grid,std::vector<TravelCell> terrain,std::vector<U32> limits,U32 slots)
        :field(grid,std::move(terrain)),quota(std::move(limits)),lines(grid.size()) {
        if (quota.size()!=grid.size()) throw std::invalid_argument("invalid flow dimensions");
        exits.fill(none);
        grow(slots);
    }
    void grow(U32 n) {
        if (n<visits.size()) throw std::invalid_argument("cannot shrink visit slots");
        if (n==visits.size()) return;
        active.reserve(std::min(n,field.grid().size()));
        visits.reserve(n);
        links.reserve(n);
        far.reserve(n);
        done.reserve(n);
        batch.reserve(n);
        visits.resize(n);
        links.resize(n,none);
    }
    bool allowed(CellIndex i) const noexcept {
        return quota[i] && field.labels()[i].reachable();
    }
    void activate(CellIndex i) noexcept {
        lines[i].position=static_cast<U32>(active.size());
        active.push_back(i);
    }
    // Called only after an external edit, before any admissions. Marks for
    // newly blocked queues are retained with the same head and tail.
    void refresh(CellIndex i) noexcept {
        auto& line=lines[i];
        if (!line.count) return;
        if (allowed(i)) {
            if (line.position==none) {
                counts.stalled-=line.count;
                activate(i);
            }
        } else if (line.position!=none) {
            counts.stalled+=line.count;
            active[line.position]=active.back();
            lines[active.back()].position=line.position;
            active.pop_back();
            line.position=none;
        }
    }
    void changed(std::span<const FlowEdit> edits) noexcept {
        for (auto i:field.affected()) refresh(i);
        for (const auto& e:edits) if (e.before_quota!=e.after_quota) refresh(e.travel.index);
    }
    void enqueue(VisitId id) noexcept {
        auto& trip=visits[id];
        trip.stage=VisitStage::queued;
        const auto at=trip.cell;
        auto& line=lines[at];
        if (line.first==none) {
            line.first=id;
            if (allowed(at)) activate(at);
        } else links[line.last]=id;
        links[id]=none;
        line.last=id;
        ++line.count;
        if (line.position==none) ++counts.stalled;
        ++counts.queued;
    }
    // Short hops use absolute times modulo 32. Long hops stay in a heap
    // until due. Both feed the same ordered ingress batch on arrival.
    struct Later {
        const std::vector<Visit>& visits;
        bool operator()(VisitId a,VisitId b) const noexcept {
            return visits[a].due>visits[b].due;
        }
    };
    void depart(VisitId id) {
        const auto at=visits[id].due;
        if (at-time<wheel) {
            const auto k=static_cast<U32>(at)%wheel;
            links[id]=exits[k];
            exits[k]=id;
            occupied|=U32{1}<<k;
        } else {
            far.push_back(id);
            std::push_heap(far.begin(),far.end(),Later{visits});
        }
        ++counts.moving;
    }
    U64 next_action() const noexcept {
        if (counts.pending || !active.empty()) return time;
        auto when=far.empty()?UINT64_MAX:visits[far.front()].due;
        if (occupied) {
            const auto mask=std::rotr(occupied,static_cast<int>(time%wheel));
            when=std::min(when,time+static_cast<U32>(std::countr_zero(mask)));
        }
        return when;
    }
    void land(VisitId id) {
        auto& t=visits[id];
        t.cell=t.to;
        t.to=no_cell;
        t.ready=time;
        t.entered=t.due=0;
        --counts.moving;
        batch.add(id);
    }
    void arrivals() {
        const auto slot=static_cast<U32>(time)%wheel;
        for (auto id=exits[slot];id!=none;id=links[id]) land(id);
        exits[slot]=none;
        occupied&=~(U32{1}<<slot);
        while (!far.empty() && visits[far.front()].due==time) {
            std::pop_heap(far.begin(),far.end(),Later{visits});
            land(far.back());
            far.pop_back();
        }
        batch.drain([&](VisitId id){enqueue(id);});
        counts.pending=0;
    }
    // Avoid overflow without restricting the common case to a shorter
    // clock. A final arrival must leave room to execute its service tick.
    void check_clock() const {
        if (time>=last_clock) throw std::overflow_error("flow clock exhausted");
        if (last_clock-time>UINT32_MAX) return;
        const auto labels=field.labels();
        for (const auto& trip:visits) {
            if (trip.id==none) continue;
            const bool moving=trip.stage==VisitStage::moving;
            if (moving && trip.due!=time) continue;
            const auto i=moving?trip.to:trip.cell;
            if (allowed(i) && labels[i].cost-labels[labels[i].next].cost>=last_clock-time)
                throw std::overflow_error("flow hop out of range");
        }
    }
    std::span<const Served> step() {
        check_clock();
        arrivals();
        done.clear();
        const auto labels=field.labels();
        std::size_t kept=0;
        for (auto cell:active) {
            auto& line=lines[cell];
            const auto n=std::min(line.count,quota[cell]);
            const auto target=labels[cell].next;
            const auto duration=labels[cell].cost-labels[target].cost;
            for (U32 k=0;k<n;++k) {
                const auto id=line.first;
                line.first=links[id];
                auto& trip=visits[id];
                trip.waited+=time-trip.ready;
                if (target==cell) batch.add(id);
                else {
                    trip.stage=VisitStage::moving;
                    trip.to=target;
                    trip.entered=time;
                    trip.due=time+duration;
                    depart(id);
                }
            }
            counts.queued-=n;
            line.count-=n;
            if (line.count) {
                line.position=static_cast<U32>(kept);
                active[kept++]=cell;
            } else line={};
        }
        active.resize(kept);
        batch.drain([&](VisitId id){
            auto& trip=visits[id];
            done.push_back({id,trip.cell,trip.start,time,trip.waited});
            trip={};
        });
        ++time;
        return done;
    }
    bool valid(const Visit& v) const {
        if (v.id>=visits.size() || v.cell>=lines.size() || v.start>v.ready || v.ready>time)
            return false;
        const bool at_rest=v.to==no_cell && !v.entered && !v.due;
        const auto previous=v.ready-v.start;
        const auto possible=[&](U64 wait){return previous?wait<previous:!wait;};
        switch (v.stage) {
        case VisitStage::pending:
            return time<last_clock && at_rest && v.start==time && !v.waited;
        case VisitStage::queued:
            return at_rest && v.ready<time && possible(v.waited);
        case VisitStage::moving: {
            if (v.to>=lines.size() || v.to==v.cell || v.entered<v.ready ||
                v.entered>=time || v.due<time || v.due>=last_clock ||
                v.due-v.entered>UINT32_MAX || v.waited<v.entered-v.ready ||
                !possible(v.waited-(v.entered-v.ready))) return false;
            // The committed duration and old route can predate field edits.
            const auto neighbors=field.grid().neighbors(v.cell);
            return std::find(neighbors.begin(),neighbors.end(),v.to)!=neighbors.end();
        }
        default:return false;
        }
    }
    bool load(std::span<const Visit> live) {
        std::vector<VisitId> waiting;
        VisitId previous=none;
        for (const auto& v:live) {
            if ((previous!=none && v.id<=previous) || !valid(v)) return false;
            previous=v.id;
            visits[v.id]=v;
            if (v.stage==VisitStage::moving) depart(v.id);
            else if (v.stage==VisitStage::queued) waiting.push_back(v.id);
            else {
                batch.add(v.id);
                ++counts.pending;
            }
        }
        std::sort(waiting.begin(),waiting.end(),[&](VisitId a,VisitId b) {
            return std::tie(visits[a].ready,a)<std::tie(visits[b].ready,b);
        });
        for (auto id:waiting) enqueue(id);
        return true;
    }
    static std::unique_ptr<Impl> rebuild(AccessFlowState&& state) {
        const auto grid=state.grid;
        if (state.now>last_clock || state.visits.size()>state.slots ||
            state.cells.size()!=grid.size() || state.quota.size()!=grid.size()) return {};
        auto next=std::make_unique<Impl>(grid,std::move(state.cells),
                                         std::move(state.quota),state.slots);
        next->time=state.now;
        if (!next->load(state.visits)) return {};
        return next;
    }
};

AccessFlow::AccessFlow(Lattice grid,std::vector<TravelCell> cells,
                       std::vector<U32> quota,U32 slots)
    :impl_(std::make_unique<Impl>(grid,std::move(cells),std::move(quota),slots)) {}
AccessFlow::AccessFlow(AccessFlowState state):impl_(Impl::rebuild(std::move(state))) {
    if (!impl_) throw std::invalid_argument("invalid access flow state");
}
AccessFlow::~AccessFlow()=default;
AccessFlow::AccessFlow(AccessFlow&&) noexcept=default;
AccessFlow& AccessFlow::operator=(AccessFlow&&) noexcept=default;
const AccessMap& AccessFlow::field() const noexcept { return impl_->field; }
std::span<const U32> AccessFlow::quota() const noexcept { return impl_->quota; }
U32 AccessFlow::slots() const noexcept { return static_cast<U32>(impl_->visits.size()); }
U64 AccessFlow::now() const noexcept { return impl_->time; }
AccessTraffic AccessFlow::counts() const noexcept { return impl_->counts; }
U32 AccessFlow::queue_size(CellIndex i) const { return impl_->lines.at(i).count; }
U64 AccessFlow::storage_bytes() const noexcept {
    const auto& p=*impl_;
    return p.field.storage_bytes()+bytes(p.quota)+bytes(p.lines)+bytes(p.active)+
        bytes(p.visits)+bytes(p.links)+bytes(p.far)+bytes(p.done)+
        bytes(p.batch.bits)+bytes(p.batch.words);
}
const Visit* AccessFlow::find(VisitId id) const noexcept {
    return id<slots() && impl_->visits[id].id!=none ? &impl_->visits[id]:nullptr;
}
void AccessFlow::grow(U32 n) { impl_->grow(n); }
bool AccessFlow::submit(VisitId id,CellIndex at) {
    auto& p=*impl_;
    if (id>=slots() || p.visits[id].id!=none || at>=p.lines.size() || p.time>=last_clock)
        return false;
    p.visits[id]={id,at,no_cell,VisitStage::pending,p.time,p.time,0,0,0};
    p.batch.add(id);
    ++p.counts.pending;
    return true;
}
bool AccessFlow::apply(std::span<const FlowEdit> edits) {
    auto& p=*impl_;
    if (!patch(p.field,p.quota,edits)) return false;
    p.version.reset();
    p.changed(edits);
    return true;
}
FlowPreparation AccessFlow::fork_field() const {
    auto& p=*impl_;
    if (!p.version) p.version=std::make_shared<const FieldVersion>();
    return FlowPreparation(std::make_unique<FlowPreparation::Impl>(p.field,p.quota,p.version));
}
bool AccessFlow::publish(FlowPreparation& change) noexcept {
    auto& p=*impl_;
    if (!change.prepared() || change.impl_->source!=p.version) return false;
    auto& b=*change.impl_;
    std::swap(p.field,*b.field);
    p.quota.swap(b.quota);
    p.version=b.source=std::move(b.next);
    p.changed(b.edits);
    return true;
}
U64 AccessFlow::next_action() const noexcept { return impl_->next_action(); }
bool AccessFlow::skip_to(U64 at) noexcept {
    auto& p=*impl_;
    if (at==p.time) return true;
    if (at<p.time || at>last_clock || at>p.next_action()) return false;
    p.time=at;
    p.done.clear();
    return true;
}
std::span<const Served> AccessFlow::step() { return impl_->step(); }
AccessFlowState AccessFlow::snapshot() const {
    const auto& p=*impl_;
    const auto cells=p.field.cells();
    AccessFlowState state{p.field.grid(),slots(),p.time,{cells.begin(),cells.end()},p.quota,{}};
    state.visits.reserve(p.counts.total());
    for (const auto& trip:p.visits) if (trip.id!=none) state.visits.push_back(trip);
    return state;
}
bool AccessFlow::restore(AccessFlowState state) {
    const auto grid=impl_->field.grid();
    if (state.grid.width()!=grid.width() || state.grid.height()!=grid.height() ||
        state.grid.spherical()!=grid.spherical() || state.slots!=slots()) return false;
    auto candidate=Impl::rebuild(std::move(state));
    if (!candidate) return false;
    impl_.swap(candidate);
    return true;
}
} // namespace meridian::planet
