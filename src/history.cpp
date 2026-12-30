#include <meridian/history.hpp>
#include <algorithm>
#include <array>
#include <iterator>
#include <set>
#include <stdexcept>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U64 bytes(HistoryCapacity used) noexcept {
    return 24+32ULL*used.facts+8ULL*used.links;
}
void check(bool valid) {
    if (!valid) throw ArchiveError("invalid causal history");
}
}

struct CausalHistory::Impl {
    struct Row { Fact fact; U32 offset,count; };
    const HistoryCapacity cap;
    std::vector<Row> events;
    std::vector<FactId> edges;
    FactId first=1,next=1;
    U32 tail=0,used=0;

    explicit Impl(HistoryCapacity c):cap(c),events(c.facts),edges(c.links) {}
    U32 slot(FactId id) const noexcept {return static_cast<U32>((id-1)%cap.facts);}
    const Row& at(FactId id) const noexcept {return events[slot(id)];}
    U32 forward(U32 pos) const noexcept {return pos+1==cap.links?0:pos+1;}
    template<class Visit>
    void visit(const Row& row,Visit consume) const {
        auto pos=row.offset;
        for (U32 i=0;i<row.count;++i) {
            consume(edges[pos]);
            pos=forward(pos);
        }
    }
    // Each evicted row releases *its own* parents. References to the
    // evicted row in newer records keep the original id, never a slot.
    FactId insert(Fact f,std::span<const FactId> parents) noexcept {
        while (next-first==cap.facts || parents.size()>cap.links-used) {
            used-=at(first).count;
            ++first;
        }
        const auto count=static_cast<U32>(parents.size());
        events[slot(next)]={f,tail,count};
        for (FactId id:parents) {
            edges[tail]=id;
            tail=forward(tail);
        }
        used+=count;
        return next++;
    }
};

CausalHistory::CausalHistory(HistoryCapacity cap) {
    if (!cap.facts) throw std::invalid_argument("empty fact capacity");
    impl_=std::make_unique<Impl>(cap);
}
CausalHistory::~CausalHistory()=default;
CausalHistory::CausalHistory(CausalHistory&&) noexcept=default;
CausalHistory& CausalHistory::operator=(CausalHistory&&) noexcept=default;
HistoryCapacity CausalHistory::capacity() const noexcept {return impl_->cap;}
HistoryCapacity CausalHistory::retained() const noexcept {
    return {static_cast<U32>(next()-first()),impl_->used};
}
U64 CausalHistory::storage_bytes() const noexcept {
    return impl_->events.capacity()*sizeof(Impl::Row)+impl_->edges.capacity()*sizeof(FactId);
}
FactId CausalHistory::first() const noexcept {return impl_->first;}
FactId CausalHistory::next() const noexcept {return impl_->next;}
std::optional<Fact> CausalHistory::get(FactId id) const noexcept {
    if (id<first() || id>=next()) return std::nullopt;
    return impl_->at(id).fact;
}
FactId CausalHistory::append(Fact f,std::span<const FactId> parents) {
    if (next()==UINT64_MAX) throw std::overflow_error("fact ids exhausted");
    if (parents.size()>max_causes || parents.size()>capacity().links ||
        (next()!=first() && f.tick<impl_->at(next()-1).fact.tick))
        throw std::invalid_argument("invalid fact");
    std::array<FactId,max_causes> sorted;
    U32 n=0;
    for (FactId id:parents) {
        if (!id || id>=next()) throw std::invalid_argument("invalid cause");
        auto at=n;
        while (at && sorted[at-1]>id) {sorted[at]=sorted[at-1];--at;}
        if (at && sorted[at-1]==id) throw std::invalid_argument("duplicate cause");
        sorted[at]=id;
        ++n;
    }
    return impl_->insert(f,{sorted.data(),n});
}

Explanation CausalHistory::explain(FactId root,U32 limit) const {
    if (!root || root>=next()) throw std::out_of_range("unknown fact");
    Explanation result;
    std::set<FactId> queue{root};
    // Every edge decreases the id strictly. The greatest pending id
    // cannot be reached again once removed, even for a diamond graph.
    while (!queue.empty() && result.records.size()<limit) {
        auto pos=std::prev(queue.end());
        const auto id=*pos;
        if (id<first()) break;
        queue.erase(pos);
        const auto& row=impl_->at(id);
        auto& item=result.records.emplace_back(Evidence{id,row.fact,{}});
        item.causes.reserve(row.count);
        impl_->visit(row,[&](auto parent) {
            item.causes.push_back(parent);
            queue.insert(parent);
        });
    }
    std::reverse(result.records.begin(),result.records.end());
    for (auto id:queue) (id<first()?result.expired:result.omitted).push_back(id);
    return result;
}

void CausalHistory::write(ArchiveWriter& out,U32 tag) const {
    if (first()!=next() && impl_->at(next()-1).fact.tick>out.info().tick)
        throw ArchiveError("history ahead of archive");
    const auto size=retained();
    out.begin({tag,1,bytes(size)});
    out.integer(capacity().facts);
    out.integer(capacity().links);
    out.integer(first());
    out.integer(size.facts);
    out.integer(size.links);
    for (FactId id=first();id<next();++id) {
        const auto& r=impl_->at(id);
        out.integer(r.fact.tick);
        out.integer(r.fact.subject);
        out.integer(r.fact.value);
        out.integer(r.fact.kind);
        out.integer(r.count);
        impl_->visit(r,[&](FactId parent){out.integer(parent);});
    }
    out.end();
}
CausalHistory CausalHistory::read(ArchiveReader& in,U32 tag,HistoryCapacity limits) {
    const auto chunk=in.expect(tag);
    const HistoryCapacity cap{in.integer<U32>(),in.integer<U32>()};
    const auto first=in.integer<FactId>();
    const HistoryCapacity used{in.integer<U32>(),in.integer<U32>()};
    check(cap.facts && cap.facts<=limits.facts && cap.links<=limits.links &&
          used.facts<=cap.facts && used.links<=cap.links &&
          used.links<=U64{used.facts}*max_causes && first &&
          (used.facts || first==1) && first<=UINT64_MAX-used.facts && chunk.bytes==bytes(used));
    CausalHistory result(cap);
    auto& p=*result.impl_;
    p.first=p.next=first;
    Tick previous=0;
    std::array<FactId,max_causes> causes;
    for (U32 i=0;i<used.facts;++i) {
        Fact f{in.integer<Tick>(),in.integer<U64>(),in.integer<U64>(),in.integer<U32>()};
        const auto count=in.integer<U32>();
        check(f.tick>=previous && f.tick<=in.info().tick && count<=max_causes &&
              count<=used.links-p.used);
        previous=f.tick;
        FactId last=0;
        for (U32 k=0;k<count;++k) {
            const auto id=in.integer<FactId>();
            check(id>last && id<p.next);
            causes[k]=last=id;
        }
        p.insert(f,{causes.data(),count});
    }
    check(result.retained()==used && result.first()==first);
    in.end();
    return result;
}
} // namespace meridian
