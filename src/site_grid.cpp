#include <meridian/site_grid.hpp>
#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
using I32=std::int32_t;
using I64=std::int64_t;
using Key=std::tuple<I32,I32,I32>;
using Error=PlacementError;
Key key(I32 x,I32 y,I32 layer) noexcept { return {layer,y>>5,x>>5}; }
U32 within(I32 coord) noexcept { return static_cast<U32>(coord)&31u; }
U64 area(const Plot& r) noexcept { return U64{r.width}*r.height; }
bool valid(const Plot& r) noexcept {
    return r.id && r.width && r.height && I64{r.x}+r.width-1<=INT32_MAX &&
        I64{r.y}+r.height-1<=INT32_MAX;
}
struct Page {
    std::array<U64,1024> cells{};
    U32 used{};
};
}
struct SiteGrid::Impl {
    GridLimits limits;
    std::map<Key,Page> pages;
    std::map<U64,Plot> plots;
    U64 cells{};
    explicit Impl(GridLimits l):limits(l) {}
    Placement change(std::span<const Plot> add,std::span<const U64> remove,bool commit) {
        std::set<U64> erase;
        std::map<U64,Plot> insert;
        std::map<Key,Page> edits;
        U64 count=cells;
        auto resident=pages.size();
        for (auto id:remove) {
            auto it=plots.find(id);
            if (it==plots.end()) return {Error::missing,id};
            if (!erase.insert(id).second) return {Error::duplicate,id};
            count-=area(it->second);
        }
        if (plots.size()-erase.size()+add.size()>limits.plots) return {Error::capacity};
        for (const auto& r:add) {
            if (!valid(r)) return {Error::invalid,r.id};
            if (plots.contains(r.id) && !erase.contains(r.id)) return {Error::duplicate,r.id};
            if (insert.empty() || insert.rbegin()->first<r.id) insert.emplace_hint(insert.end(),r.id,r);
            else if (!insert.emplace(r.id,r).second) return {Error::duplicate,r.id};
            if (area(r)>limits.cells-count) return {Error::capacity,r.id};
            count+=area(r);
        }
        auto stamp=[&](const Plot& r,bool placing)->Placement {
            for (I64 v=r.y;v<I64{r.y}+r.height;++v) {
                const auto y=static_cast<I32>(v);
                for (I64 u=r.x;u<I64{r.x}+r.width;) {
                    const auto x=static_cast<I32>(u);
                    const auto k=key(x,y,r.layer);
                    auto [it,fresh]=edits.try_emplace(k);
                    auto& p=it->second;
                    if (fresh) {
                        auto prev=pages.find(k);
                        if (prev!=pages.end()) p=prev->second;
                    }
                    const auto off=within(y)*32+within(x);
                    const auto length=static_cast<U32>(std::min<I64>(32-within(x),I64{r.x}+r.width-u));
                    if (placing) {
                        if (!p.used && ++resident>limits.pages) return {Error::capacity,r.id};
                        for (U32 j=0;j<length;++j) {
                            auto& id=p.cells[off+j];
                            if (id) return {Error::occupied,r.id,id,static_cast<I32>(u+j),y};
                            id=r.id;
                        }
                        p.used+=length;
                    } else {
                        std::fill_n(p.cells.begin()+off,length,U64{0});
                        p.used-=length;
                        if (!p.used) --resident;
                    }
                    u+=length;
                }
            }
            return {Error::none};
        };
        for (auto id:erase) static_cast<void>(stamp(plots.at(id),false));
        for (auto& [id,r]:insert) {
            auto result=stamp(r,true);
            if (!result.accepted()) return result;
        }
        if (commit) {
            // Every allocation above occurs before publishing any change.
            for (auto it=edits.begin();it!=edits.end();) {
                pages.erase(it->first);
                if (!it->second.used) it=edits.erase(it); else ++it;
            }
            if (pages.empty()) pages.swap(edits);
            else pages.merge(edits);
            for (auto id:erase) plots.erase(id);
            if (plots.empty()) plots.swap(insert);
            else plots.merge(insert);
            cells=count;
        }
        return {Error::none};
    }
};
SiteGrid::SiteGrid(GridLimits limits) : impl_(std::make_unique<Impl>(limits)) {}
SiteGrid::~SiteGrid()=default;
SiteGrid::SiteGrid(SiteGrid&&) noexcept=default;
SiteGrid& SiteGrid::operator=(SiteGrid&&) noexcept=default;
U64 SiteGrid::owner(I32 x,I32 y,I32 z) const noexcept {
    auto it=impl_->pages.find(key(x,y,z));
    return it==impl_->pages.end()?0:it->second.cells[within(y)*32+within(x)];
}
const Plot* SiteGrid::find(U64 id) const noexcept {
    auto it=impl_->plots.find(id);
    return it==impl_->plots.end()?nullptr:&it->second;
}
U64 SiteGrid::occupied() const noexcept { return impl_->cells; }
std::size_t SiteGrid::pages() const noexcept { return impl_->pages.size(); }
std::size_t SiteGrid::size() const noexcept { return impl_->plots.size(); }
Placement SiteGrid::preview(std::span<const Plot> add,std::span<const U64> remove) const {
    return impl_->change(add,remove,false);
}
Placement SiteGrid::apply(std::span<const Plot> add,std::span<const U64> remove) {
    return impl_->change(add,remove,true);
}
std::vector<Plot> SiteGrid::snapshot() const {
    std::vector<Plot> v;
    v.reserve(size());
    for (const auto& [id,plot]:impl_->plots) v.push_back(plot);
    return v;
}
void SiteGrid::write(ArchiveWriter& out,U32 tag) const {
    out.begin({tag,1,28ULL*size()});
    for (const auto& [id,r]:impl_->plots) {
        out.integer(id);
        out.integer(r.x); out.integer(r.y);
        out.integer(r.width); out.integer(r.height);
        out.integer(r.layer);
    }
    out.end();
}
SiteGrid SiteGrid::read(ArchiveReader& in,U32 tag,GridLimits limits) {
    const auto chunk=in.expect(tag);
    if (chunk.bytes%28 || chunk.bytes/28>limits.plots) throw ArchiveError("invalid plot count");
    std::vector<Plot> data(static_cast<std::size_t>(chunk.bytes/28));
    U64 prior=0;
    for (auto& r:data) {
        r={in.integer<U64>(),in.integer<I32>(),in.integer<I32>(),in.integer<U32>(),
           in.integer<U32>(),in.integer<I32>()};
        if (r.id<=prior) throw ArchiveError("invalid plot order");
        prior=r.id;
    }
    in.end();
    SiteGrid result(limits);
    if (!result.apply(data).accepted()) throw ArchiveError("invalid or overlapping plots");
    return result;
}
} // namespace meridian
