#include <meridian/site_plan.hpp>
#include <algorithm>
#include <list>
#include <map>
#include <utility>

namespace meridian {
namespace {
using U64=std::uint64_t;
using U32=std::uint32_t;
using I32=std::int32_t;
using Batch=std::vector<SiteEdit>;
using Error=PlacementError;
bool valid(const SiteRecord& record) noexcept {
    const auto& p=record.plot;
    return p.id && p.width && p.height &&
        std::int64_t{p.x}+p.width-1<=INT32_MAX &&
        std::int64_t{p.y}+p.height-1<=INT32_MAX;
}
bool well_formed(const SiteEdit& edit) noexcept {
    return edit.id() && edit.before!=edit.after &&
        (!edit.before || valid(*edit.before)) &&
        (!edit.after || (valid(*edit.after) && edit.after->plot.id==edit.id()));
}
std::optional<SiteRecord> value(const SiteRecord* p) {
    return p?std::optional{*p}:std::nullopt;
}
bool canonical(std::span<const SiteEdit> edits) noexcept {
    U64 prior=0;
    for (const auto& e:edits) {
        if (e.id()<=prior || !well_formed(e)) return false;
        prior=e.id();
    }
    return true;
}
void order(Batch& data) {
    std::sort(data.begin(),data.end(),[](const auto& a,const auto& b){return a.id()<b.id();});
}
}
struct SitePlan::Impl {
    U64 base;
    std::shared_ptr<const std::vector<SiteRecord>> original;
    GridLimits limits;
    U32 history;
    SiteGrid grid;
    std::optional<SiteView> index;
    std::map<U64,SiteEdit> net;
    std::list<Batch> past,future;

    Impl(U64 source,std::shared_ptr<const std::vector<SiteRecord>> records,
         GridLimits budget,U32 count)
        : base(source),original(std::move(records)),limits(budget),history(count),grid(budget) {
        std::vector<Plot> all;
        all.reserve(original->size());
        for (auto& record:*original) all.push_back(record.plot);
        if (!grid.apply(all).accepted()) throw std::invalid_argument("invalid site baseline");
    }
    const SiteRecord* initial(U64 id) const noexcept {
        auto it=std::lower_bound(original->begin(),original->end(),id,
            [](const auto& a,U64 b){return a.plot.id<b;});
        return it!=original->end() && it->plot.id==id ? &*it : nullptr;
    }
    const SiteRecord* find(U64 id) const noexcept {
        auto it=net.find(id);
        if (it==net.end()) return initial(id);
        return it->second.after?&*it->second.after:nullptr;
    }

    // All checks see the same starting state. First free old footprints,
    // then let SiteGrid validate replacements as a single transaction.
    Placement change(std::span<const SiteEdit> data,bool reverse,bool commit) {
        std::vector<U64> remove;
        std::vector<Plot> add;
        std::map<U64,SiteEdit> pending;
        remove.reserve(data.size());
        add.reserve(data.size());
        U64 prior=0;
        for (const auto& edit:data) {
            const auto id=edit.id();
            if (!well_formed(edit)) return {Error::invalid,id};
            if (prior==id) return {Error::duplicate,id};
            prior=id;
            const auto& from=reverse ? edit.after : edit.before;
            const auto& to=reverse ? edit.before : edit.after;
            if (from!=value(find(id))) return {Error::stale,id};
            if (from) remove.push_back(id);
            if (to) add.push_back(to->plot);
            if (commit) {
                auto original_record=value(initial(id));
                if (original_record!=to) pending.emplace(id,SiteEdit{original_record,to});
            }
        }
        if (!commit) return grid.preview(add,remove);
        // Stage the persistent tree as well. If any allocation fails or
        // the occupancy test rejects, readers keep the original version.
        SiteView next;
        if (index) next=index->changed(data,reverse);
        const auto result=grid.apply(add,remove);
        if (result.accepted()) {
            for (const auto& edit:data) net.erase(edit.id());
            net.merge(pending);
            if (index) index=std::move(next);
        }
        return result;
    }
    bool history_step(std::list<Batch>& from,std::list<Batch>& to,bool reverse) {
        if (from.empty()) return false;
        const auto it=std::prev(from.end());
        if (!change(*it,reverse,true).accepted()) throw std::logic_error("invalid site history");
        to.splice(to.end(),from,it);
        return true;
    }
};

SitePlan::SitePlan(U64 base,std::vector<SiteRecord> original,GridLimits limits,U32 history) {
    if (original.size()>limits.plots) throw std::invalid_argument("site exceeds baseline limit");
    auto less=[](auto& a,auto& b){return a.plot.id<b.plot.id;};
    if (!std::is_sorted(original.begin(),original.end(),less))
        std::sort(original.begin(),original.end(),less);
    auto data=std::make_shared<const std::vector<SiteRecord>>(std::move(original));
    impl_=std::make_unique<Impl>(base,std::move(data),limits,history);
}
SitePlan::~SitePlan()=default;
SitePlan::SitePlan(SitePlan&&) noexcept=default;
SitePlan& SitePlan::operator=(SitePlan&&) noexcept=default;
const SiteGrid& SitePlan::grid() const noexcept { return impl_->grid; }
const SiteRecord* SitePlan::find(U64 id) const noexcept { return impl_->find(id); }
std::vector<SiteRecord> SitePlan::records() const {
    if (impl_->net.empty()) return *impl_->original;
    std::vector<SiteRecord> data;
    data.reserve(impl_->grid.size());
    auto item=impl_->net.begin();
    const auto end=impl_->net.end();
    auto emit=[&]() {
        if (item->second.after) data.push_back(*item->second.after);
        ++item;
    };
    for (auto& r:*impl_->original) {
        while (item!=end && item->first<r.plot.id) emit();
        if (item!=end && item->first==r.plot.id) emit();
        else data.push_back(r);
    }
    while (item!=end) emit();
    return data;
}
SiteView SitePlan::view() {
    auto& p=*impl_;
    if (!p.index) {
        if (p.net.empty()) p.index=SiteView::build(*p.original);
        else p.index=SiteView::build(records());
    }
    return *p.index;
}
Placement SitePlan::preview(std::span<const SiteEdit> batch) const {
    Batch sorted(batch.begin(),batch.end());
    order(sorted);
    return impl_->change(sorted,false,false);
}
Placement SitePlan::apply(std::span<const SiteEdit> batch) {
    if (batch.empty()) return {Error::none};
    std::list<Batch> staged;
    auto& sorted=staged.emplace_back(batch.begin(),batch.end());
    order(sorted);
    auto& p=*impl_;
    const auto result=p.change(sorted,false,true);
    if (result.accepted()) {
        p.future.clear();
        if (p.history) {
            p.past.splice(p.past.end(),staged);
            if (p.past.size()>p.history) p.past.pop_front();
        }
    }
    return result;
}
bool SitePlan::can_undo() const noexcept { return !impl_->past.empty(); }
bool SitePlan::can_redo() const noexcept { return !impl_->future.empty(); }
bool SitePlan::undo() { return impl_->history_step(impl_->past,impl_->future,true); }
bool SitePlan::redo() { return impl_->history_step(impl_->future,impl_->past,false); }
std::size_t SitePlan::changes() const noexcept { return impl_->net.size(); }
SitePatch SitePlan::patch() const {
    SitePatch out{impl_->base,{}};
    out.edits.reserve(changes());
    for (auto& entry:impl_->net) out.edits.push_back(entry.second);
    return out;
}
bool SitePlan::restore(const SitePatch& patch) {
    auto& p=*impl_;
    if (patch.base!=p.base || !canonical(patch.edits)) return false;
    auto next=std::make_unique<Impl>(p.base,p.original,p.limits,p.history);
    if (!next->change(patch.edits,false,true).accepted()) return false;
    if (p.index) {
        // Reapply only the net difference from the current plan. A reload
        // of the same patch can keep all immutable pages.
        Batch delta;
        auto a=p.net.begin(),b=next->net.begin();
        while (a!=p.net.end() || b!=next->net.end()) {
            if (b==next->net.end() || (a!=p.net.end() && a->first<b->first)) {
                delta.push_back({a->second.after,a->second.before});
                ++a;
            } else if (a==p.net.end() || b->first<a->first) {
                delta.push_back(b->second);
                ++b;
            } else {
                if (a->second.after!=b->second.after)
                    delta.push_back({a->second.after,b->second.after});
                ++a; ++b;
            }
        }
        next->index=p.index->changed(delta,false);
    }
    impl_=std::move(next);
    return true;
}

void SitePatch::write(ArchiveWriter& out,U32 tag) const {
    if (edits.size()>UINT32_MAX || !canonical(edits)) throw ArchiveError("invalid site edits");
    U64 bytes=12;
    for (auto& e:edits) bytes+=9+(e.before?28:0)+(e.after?28:0);
    out.begin({tag,1,bytes});
    out.integer(base);
    out.integer(static_cast<U32>(edits.size()));
    auto emit=[&](const SiteRecord& r) {
        out.integer(r.plot.x); out.integer(r.plot.y);
        out.integer(r.plot.width); out.integer(r.plot.height);
        out.integer(r.plot.layer); out.integer(r.token);
    };
    for (auto& e:edits) {
        out.integer(e.id());
        out.integer<std::uint8_t>(static_cast<std::uint8_t>((e.before?1:0)+(e.after?2:0)));
        if (e.before) emit(*e.before);
        if (e.after) emit(*e.after);
    }
    out.end();
}
SitePatch SitePatch::read(ArchiveReader& in,U32 tag,U32 max_edits) {
    static_cast<void>(in.expect(tag));
    SitePatch result;
    result.base=in.integer<U64>();
    const auto n=in.integer<U32>();
    if (n>max_edits || in.remaining()<37ULL*n || in.remaining()>65ULL*n)
        throw ArchiveError("invalid site edit count");
    result.edits.reserve(n);
    auto record=[&](U64 id)->SiteRecord {
        return {{id,in.integer<I32>(),in.integer<I32>(),in.integer<U32>(),
                    in.integer<U32>(),in.integer<I32>()},in.integer<U64>()};
    };
    U64 previous=0;
    for (U32 i=0;i<n;++i) {
        const auto id=in.integer<U64>();
        const auto mask=in.integer<std::uint8_t>();
        if (id<=previous || !mask || mask>3) throw ArchiveError("invalid site edit header");
        auto& e=result.edits.emplace_back();
        if (mask&1u) e.before=record(id);
        if (mask&2u) e.after=record(id);
        if (!well_formed(e)) throw ArchiveError("invalid site edit");
        previous=id;
    }
    in.end();
    return result;
}
} // namespace meridian
