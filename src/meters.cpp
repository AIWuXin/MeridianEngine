#include <meridian/meters.hpp>
#include <meridian/detail/paged_array.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <stdexcept>
#include <utility>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
struct Revision {};

// An active row is a line anchored at its *end*. The unspent part of its
// final step is enough to recover its exact value at any earlier boundary.
// No large signed products, including when rate is INT64_MIN.
U64 magnitude(std::int64_t rate) noexcept {
    const auto value=static_cast<U64>(rate);
    return rate<0?U64{0}-value:value;
}
struct Row {
    Tick due{};
    U64 target{},unused{};
    std::int64_t rate{};
    bool make(Meter m,Tick at) noexcept {
        target=m.target;
        rate=m.rate;
        due=unused=0;
        if (!rate) return m.value==m.target;
        if (rate>0?m.value>=m.target:m.value<=m.target) return false;
        const auto distance=rate>0?m.target-m.value:m.value-m.target;
        const auto speed=magnitude(rate);
        const auto complete=(distance-1)/speed;
        if (complete>=UINT64_MAX-at) return false;
        due=at+complete+1;
        unused=speed-(distance-complete*speed);
        return true;
    }
    Meter read(Tick at) const noexcept {
        if (!rate) return {target,target,0};
        const auto speed=magnitude(rate);
        const auto remaining=(due-at-1)*speed+(speed-unused);
        return {rate>0?target-remaining:target+remaining,target,rate};
    }
};
static_assert(sizeof(Row)==32);
constexpr U32 rows_per_page=128;
// Ids remain the public, bucket and file coordinates. Only the private
// value pages may use a permutation. Growth beyond the mapped prefix has
// identity slots so older snapshots never see a modified permutation.
struct Pages {
    detail::PagedArray<Row,rows_per_page> data;
    // Keep id-order scans inside a bounded working set. The high bits
    // of a logical id still locate the correct window after packing.
    using Offsets=std::vector<std::uint16_t>;
    std::shared_ptr<const Offsets> slots;
    U32 mask{};
    U32 location(MeterId id) const noexcept {
        return slots && id<slots->size()?((id&~mask)|(*slots)[id]):id;
    }
    U32 size() const noexcept { return data.size(); }
    U32 pages() const noexcept { return data.pages(); }
    void reserve(U32 n) { data.reserve(n); }
    void grow(U32 n) { data.grow(n); }
    const Row& operator[](MeterId id) const noexcept { return data[location(id)]; }
    Row& edit(MeterId id) { return data.edit(location(id)); }
    U64 detached_bytes(const Pages& base) const noexcept {
        return data.detached_bytes(base.data);
    }
};
constexpr U32 batch=1024;
constexpr U64 row_bytes=3*sizeof(U64);
template<class Get>
void encode_rows(ArchiveWriter& writer,U32 tag,Tick now,U32 size,Get get) {
    writer.begin({tag,1,12+row_bytes*size});
    writer.integer(now);
    writer.integer(size);
    std::array<U64,batch*3> buffer;
    for (U32 first=0;first<size;) {
        const auto n=std::min(batch,size-first);
        for (U32 i=0;i<n;++i) {
            const auto m=get(first+i);
            buffer[i]=m.value;
            buffer[i+n]=m.target;
            buffer[i+2*n]=std::bit_cast<U64>(m.rate);
        }
        writer.array<U64>(std::span{buffer}.first(n*3));
        first+=n;
    }
    writer.end();
}
void encode(ArchiveWriter& writer,U32 tag,Tick now,const Pages& rows) {
    encode_rows(writer,tag,now,rows.size(),[&](U32 i){return rows[i].read(now);});
}
MeterState flatten(Tick now,const Pages& rows) {
    MeterState result{now,{}};
    result.rows.reserve(rows.size());
    for (U32 i=0;i<rows.size();++i) result.rows.push_back(rows[i].read(now));
    return result;
}
} // namespace

void MeterState::write(ArchiveWriter& writer,U32 tag) const {
    if (rows.size()>UINT32_MAX) throw std::invalid_argument("too many meters");
    Row check;
    for (const auto& m:rows)
        if (!check.make(m,now)) throw std::invalid_argument("invalid meter");
    encode_rows(writer,tag,now,static_cast<U32>(rows.size()),[&](U32 i){return rows[i];});
}

struct Meters::Impl {
    // Deadlines own dense runs of ids. Position lookup makes erasure
    // constant-time after locating a bucket. Most buckets are filled in
    // ascending order and can be delivered directly, without a sort.
    struct Group {
        std::vector<MeterId> ids;
        U32 incoming=0;
        bool ordered=true;
        void prepare() {
            const auto needed=ids.size()+incoming;
            if (needed>ids.capacity())
                ids.reserve(std::max(needed,ids.capacity()+ids.capacity()/2));
            incoming=0;
        }
        void trim() noexcept {
            // Avoid retaining millions of unused ids if a large population
            // leaves a bucket still occupied by just a few long-lived rows.
            if (ids.capacity()>64 && ids.size()*4<ids.capacity()) {
                try { std::vector<MeterId>(ids).swap(ids); }
                catch (const std::bad_alloc&) {} // optional compaction
            }
        }
    };
    struct Edit { MeterId id;Row row; };
    Tick now{};
    U32 active=0;
    Pages rows;
    // A shared token prevents both stale publication and address reuse.
    // Only a freeze allocates a new token, never an ordinary tick.
    std::shared_ptr<const Revision> version,source;
    Tick source_due=0;
    void changed() noexcept {
        version.reset();
        if (now<source_due) source.reset();
    }
    // Derived indexes never travel with a frozen save image. A position
    // is meaningful only for an active row in its current deadline bucket.
    std::vector<U32> positions;
    std::map<Tick,Group> groups;
    std::vector<MeterHit> hits;
    std::vector<Group*> growing;
    std::vector<Edit> plan;

    void grow(U32 n) {
        if (n<rows.size()) throw std::invalid_argument("cannot shrink meters");
        rows.reserve(n);
        positions.resize(n);
        if (n!=rows.size()) changed();
        rows.grow(n);
    }
    void repack(MeterLayout layout,U32 window) {
        const auto count=rows.size();
        Pages next;
        if (layout==MeterLayout::deadline) {
            // Bucket traversal is linear even for a single synchronized
            // deadline. Unscheduled rows follow all scheduled rows.
            if (window<rows_per_page || window>65536 || !std::has_single_bit(window))
                throw std::invalid_argument("invalid meter window");
            auto slots=std::make_shared<Pages::Offsets>(count);
            const auto shift=std::countr_zero(window);
            next.mask=window-1;
            std::vector<U32> cursor(count?1+((count-1)>>shift):0);
            bool identity=true,same=true;
            auto place=[&](MeterId id) {
                const auto offset=cursor[id>>shift]++;
                const auto dest=(id&~next.mask)|offset;
                identity=identity && id==dest;
                same=same && rows.location(id)==dest;
                (*slots)[id]=static_cast<std::uint16_t>(offset);
            };
            for (const auto& entry:groups) for (auto id:entry.second.ids) place(id);
            if (active<count) for (MeterId i=0;i<count;++i) if (!rows[i].rate) place(i);
            if (same) return;
            if (!identity) next.slots=std::move(slots);
        } else if (layout==MeterLayout::id) {
            if (!rows.slots) return;
        } else throw std::invalid_argument("invalid meter layout");
        next.grow(count);
        for (MeterId id=0;id<count;++id) next.edit(id)=rows[id];
        // No logical change. A pre-existing branch is still valid. Either
        // branch owns the mapping used by its pages, including after commit.
        rows=std::move(next);
    }
    void attach(Group& g,MeterId id) {
        if (!g.ids.empty() && g.ids.back()>id) g.ordered=false;
        positions[id]=static_cast<U32>(g.ids.size());
        g.ids.push_back(id);
        ++active;
    }
    void detach(Group& g,MeterId id) noexcept {
        auto pos=positions[id];
        if (pos+1!=g.ids.size()) {
            auto last=g.ids.back();
            g.ids[pos]=last;
            positions[last]=pos;
            g.ordered=false;
        }
        g.ids.pop_back();
        if (g.ids.size()<2) g.ordered=true;
        --active;
    }
    bool initialize(MeterId id,Meter m) {
        auto& row=rows.edit(id);
        if (!row.make(m,now)) return false;
        if (row.rate) attach(groups[row.due],id);
        return true;
    }
    const Row& checked(MeterId id) const {
        if (id>=rows.size()) throw std::out_of_range("meter id");
        return rows[id];
    }

    bool apply(std::span<const MeterEdit> changes) {
        if (changes.size()>rows.size()) return false;
        plan.clear();
        plan.reserve(changes.size());
        bool ordered=true;
        for (const auto& edit:changes) {
            if (edit.id>=rows.size() || rows[edit.id].read(now)!=edit.before) return false;
            Row replacement;
            if (!replacement.make(edit.after,now)) return false;
            if (!plan.empty() && plan.back().id>=edit.id) ordered=false;
            plan.push_back({edit.id,replacement});
        }
        if (!ordered) {
            std::sort(plan.begin(),plan.end(),[](const Edit& a,const Edit& b){return a.id<b.id;});
            for (std::size_t i=1;i<plan.size();++i) if (plan[i].id==plan[i-1].id) return false;
        }
        // Count the destinations first so that each bucket is reserved
        // once. Detach all affected value pages before committing. A failed
        // allocation may change capacity or sharing, never a visible value.
        growing.clear();
        try {
            Tick last=0;
            Group* destination=nullptr;
            for (const auto& edit:plan) {
                const auto& before=rows.edit(edit.id);
                if (!edit.row.rate || edit.row.due==before.due) continue;
                if (last!=edit.row.due) {
                    destination=&groups[edit.row.due];
                    last=edit.row.due;
                }
                if (!destination->incoming) growing.push_back(destination);
                ++destination->incoming;
            }
            for (auto g:growing) g->prepare();
        } catch (...) {
            for (auto g:growing) g->incoming=0;
            for (const auto& edit:plan) if (edit.row.rate) {
                auto it=groups.find(edit.row.due);
                if (it!=groups.end() && it->second.ids.empty()) groups.erase(it);
            }
            throw;
        }
        if (!plan.empty()) changed();
        // Keep empty buckets until every replacement is attached, since
        // A->B followed by B->A must not allocate during commit.
        Tick last=0;
        Group* destination=nullptr;
        for (auto& edit:plan) {
            auto& before=rows.edit(edit.id);
            if (before.due!=edit.row.due) {
                if (before.rate) detach(groups.find(before.due)->second,edit.id);
                if (edit.row.rate) {
                    if (last!=edit.row.due) {
                        destination=&groups.find(edit.row.due)->second;
                        last=edit.row.due;
                    }
                    attach(*destination,edit.id);
                }
            }
            std::swap(before,edit.row);
        }
        for (const auto& edit:plan) if (edit.row.rate) {
            auto it=groups.find(edit.row.due);
            if (it!=groups.end()) {
                if (it->second.ids.empty()) groups.erase(it);
                else it->second.trim();
            }
        }
        return true;
    }
    std::span<const MeterHit> advance(Tick end) {
        auto first=groups.begin();
        if (end<now || (first!=groups.end() && end>first->first))
            throw std::out_of_range("skipped meter boundary");
        if (first!=groups.end() && first->first==end) {
            auto& g=first->second;
            hits.reserve(g.ids.size());
            for (auto id:g.ids) static_cast<void>(rows.edit(id));
            // No more allocation from here on. Sorting invalidates positions
            // only for rows that will all be stopped before returning.
            if (!g.ordered) std::sort(g.ids.begin(),g.ids.end());
            hits.clear();
            for (auto id:g.ids) {
                auto& row=rows.edit(id);
                hits.push_back({id,row.rate,row.target,row.unused});
                row={0,row.target,0,0};
            }
            active-=static_cast<U32>(g.ids.size());
            groups.erase(first);
            version.reset();
        } else hits.clear();
        now=end;
        return hits;
    }
};

struct Meters::Frozen::Data {
    Tick now;
    Pages rows;
    std::shared_ptr<const Revision> version;
};
Meters::Meters(std::span<const Meter> initial,Tick at):impl_(std::make_unique<Impl>()) {
    if (initial.size()>UINT32_MAX) throw std::length_error("too many meters");
    impl_->now=at;
    impl_->grow(static_cast<U32>(initial.size()));
    for (MeterId i=0;i<initial.size();++i)
        if (!impl_->initialize(i,initial[i])) throw std::invalid_argument("invalid meter");
}
Meters::~Meters()=default;
Meters::Meters(Meters&&) noexcept=default;
Meters& Meters::operator=(Meters&&) noexcept=default;
Tick Meters::now() const noexcept {return impl_->now;}
U32 Meters::size() const noexcept {return impl_->rows.size();}
U32 Meters::active() const noexcept {return impl_->active;}
std::optional<Tick> Meters::next() const noexcept {
    if (impl_->groups.empty()) return std::nullopt;
    return impl_->groups.begin()->first;
}
std::optional<Tick> Meters::due(MeterId id) const {
    auto t=impl_->checked(id).due;
    if (!t) return std::nullopt;
    return t;
}
Meter Meters::at(MeterId id) const {return impl_->checked(id).read(now());}
std::span<const MeterHit> Meters::advance(Tick end) {return impl_->advance(end);}
bool Meters::apply(std::span<const MeterEdit> edits) {return impl_->apply(edits);}
void Meters::grow(U32 n) {impl_->grow(n);}
void Meters::repack(MeterLayout layout,U32 window) {impl_->repack(layout,window);}
MeterStorage Meters::storage() const noexcept {
    const auto& p=*impl_;
    MeterStorage usage{};
    usage.row_bytes=U64{p.rows.pages()}*sizeof(Row)*rows_per_page;
    usage.position_bytes=p.positions.capacity()*sizeof(U32);
    if (p.rows.slots) usage.layout_bytes=p.rows.slots->capacity()*sizeof(std::uint16_t);
    usage.deadlines=static_cast<U32>(p.groups.size());
    for (const auto& g:p.groups) usage.bucket_bytes+=g.second.ids.capacity()*sizeof(MeterId);
    usage.scratch_bytes=p.plan.capacity()*sizeof(Impl::Edit)+
        p.hits.capacity()*sizeof(MeterHit)+p.growing.capacity()*sizeof(Impl::Group*);
    return usage;
}
void Meters::release_idle() {
    std::vector<Impl::Edit>{}.swap(impl_->plan);
    std::vector<Impl::Group*>{}.swap(impl_->growing);
    if (impl_->hits.empty()) std::vector<MeterHit>{}.swap(impl_->hits);
    else impl_->hits.shrink_to_fit();
}
Meters::Frozen::Frozen(std::shared_ptr<const Data> data):data_(std::move(data)) {}
MeterState Meters::Frozen::snapshot() const {return flatten(data_->now,data_->rows);}
void Meters::Frozen::write(ArchiveWriter& writer,U32 tag) const {
    encode(writer,tag,data_->now,data_->rows);
}
Meters::Frozen Meters::freeze() const {
    if (!impl_->version) impl_->version=std::make_shared<Revision>();
    return Frozen{std::make_shared<const Frozen::Data>(Frozen::Data{now(),impl_->rows,impl_->version})};
}
Meters Meters::Frozen::branch() const {
    if (!data_) throw std::logic_error("empty meter snapshot");
    Meters copy;
    auto& p=*copy.impl_;
    p.rows=data_->rows;
    p.positions.resize(p.rows.size());
    p.now=data_->now;
    for (MeterId id=0;id<p.rows.size();++id) {
        const auto& row=p.rows[id];
        if (row.rate) p.attach(p.groups[row.due],id);
    }
    p.source=data_->version;
    p.source_due=copy.next().value_or(0);
    return copy;
}
bool Meters::commit(Meters& candidate,Tick end) noexcept {
    if (this==&candidate || !impl_ || !candidate.impl_ || !impl_->version ||
        impl_->version!=candidate.impl_->source || next()!=end || candidate.now()!=end ||
        candidate.impl_->source_due!=end || candidate.hits().size()!=impl_->groups.begin()->second.ids.size())
        return false;
    impl_.swap(candidate.impl_);
    impl_->source.reset();
    return true;
}
std::span<const MeterHit> Meters::hits() const noexcept {return impl_->hits;}
U64 Meters::detached_bytes(const Frozen& base) const noexcept {
    return base.data_?impl_->rows.detached_bytes(base.data_->rows):0;
}
MeterState Meters::snapshot() const {return flatten(now(),impl_->rows);}
bool Meters::restore(const MeterState& state) {
    if (state.rows.size()>UINT32_MAX) return false;
    try { *this=Meters(state.rows,state.now); return true; }
    catch (const std::invalid_argument&) {return false;}
}
void Meters::write(ArchiveWriter& writer,U32 tag) const {encode(writer,tag,now(),impl_->rows);}
Meters Meters::read(ArchiveReader& reader,U32 tag,U32 max_rows) {
    static_cast<void>(reader.expect(tag));
    Meters result;
    result.impl_->now=reader.integer<Tick>();
    const auto n=reader.integer<U32>();
    if (n>max_rows || reader.remaining()!=row_bytes*n) throw ArchiveError("invalid meter dimensions");
    result.grow(n);
    std::array<U64,batch*3> buffer;
    for (U32 first=0;first<n;) {
        const auto take=std::min(batch,n-first);
        reader.array<U64>(std::span{buffer}.first(take*3));
        for (U32 i=0;i<take;++i) {
            const Meter m{buffer[i],buffer[i+take],std::bit_cast<std::int64_t>(buffer[i+2*take])};
            if (!result.impl_->initialize(first+i,m)) throw ArchiveError("invalid meter row");
        }
        first+=take;
    }
    reader.end();
    return result;
}
} // namespace meridian
