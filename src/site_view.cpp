#include <meridian/site_plan.hpp>
#include "interleave.hpp"
#include <algorithm>
#include <array>
#include <utility>

namespace meridian {
namespace {
using I32=std::int32_t;
using I64=std::int64_t;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr unsigned depth=27;
U64 key(const Plot& p) noexcept {
    auto axis=[](I32 n) {return detail::spread_bits((static_cast<U32>(n)^0x80000000u)>>5);};
    return axis(p.x)|(axis(p.y)<<1);
}
SiteBox bounds(const Plot& p) noexcept {
    return {p.x,p.y,static_cast<I32>(I64{p.x}+p.width-1),static_cast<I32>(I64{p.y}+p.height-1)};
}
bool overlaps(SiteBox a,SiteBox b) noexcept {
    return a.x0<=b.x1 && a.x1>=b.x0 && a.y0<=b.y1 && a.y1>=b.y0;
}
bool encloses(SiteBox a,SiteBox b) noexcept {
    return a.x0<=b.x0 && a.x1>=b.x1 && a.y0<=b.y0 && a.y1>=b.y1;
}
U64 length(I32 a,I32 b,I32 c,I32 d) noexcept {
    return static_cast<U64>(I64{std::min(b,d)}-std::max(a,c)+1);
}
struct Write {
    U64 page,id;
    const SiteRecord* next;
    bool operator<(const Write& r) const noexcept {
        return page!=r.page?page<r.page:id<r.id;
    }
};
} // namespace

// Store a record in exactly one leaf, even when it spans thousands of
// cells. Every ancestor encloses the full rectangles, not just the origins.
struct SiteView::Node {
    using Ptr=std::shared_ptr<const Node>;
    std::array<Ptr,4> child;
    std::vector<SiteRecord> records;
    SiteBox box{INT32_MAX,INT32_MAX,INT32_MIN,INT32_MIN};
    SiteCoverage total;
    U32 pages{};
    std::size_t bytes=sizeof(Node);
    void extend(SiteBox b) noexcept {
        box.x0=std::min(box.x0,b.x0);
        box.y0=std::min(box.y0,b.y0);
        box.x1=std::max(box.x1,b.x1);
        box.y1=std::max(box.y1,b.y1);
    }
    void accumulate(const Node& c) noexcept {
        extend(c.box);
        total.cells+=c.total.cells;
        total.plots+=c.total.plots;
        bytes+=c.bytes;
        pages+=c.pages;
    }
    void append(const SiteRecord& row) {
        records.push_back(row);
        extend(bounds(row.plot));
        total.cells+=U64{row.plot.width}*row.plot.height;
        ++total.plots;
    }
    static Ptr patch(const Node* before,unsigned level,std::span<const Write> data) {
        auto next=std::make_shared<Node>();
        if (!level) {
            std::span<const SiteRecord> prior;
            if (before) prior=before->records;
            // Reserve for replacements too, but don't permanently retain
            // removed page capacity after a large demolition.
            next->records.reserve(before?prior.size():data.size());
            for (auto& w:data) {
                while (!prior.empty() && prior.front().plot.id<w.id) {
                    next->append(prior.front());
                    prior=prior.subspan(1);
                }
                if (!prior.empty() && prior.front().plot.id==w.id)
                    prior=prior.subspan(1);
                if (w.next) next->append(*w.next);
            }
            for (auto& row:prior) next->append(row);
            if (next->records.empty()) return {};
            if (next->records.capacity()>2*next->records.size())
                next->records.shrink_to_fit();
            next->bytes+=next->records.capacity()*sizeof(SiteRecord);
            next->pages=1;
            return next;
        }
        const auto shift=2*(level-1);
        for (unsigned k=0;k<4;++k) {
            auto& slot=next->child[k];
            std::size_t count=0;
            while (count<data.size() && ((data[count].page>>shift)&3)==k) ++count;
            if (count) {
                slot=patch(before?before->child[k].get():nullptr,level-1,data.first(count));
                data=data.subspan(count);
            } else if (before) slot=before->child[k];
            if (slot) next->accumulate(*slot);
        }
        if (!next->pages) return {};
        return next;
    }

    void select(SiteBox b,std::vector<SiteRecord>& out,SiteScan& scan) const {
        if (!overlaps(box,b)) return;
        if (!records.empty()) {
            ++scan.pages;
            if (encloses(b,box)) out.insert(out.end(),records.begin(),records.end());
            else {
                scan.tested+=total.plots;
                for (auto& r:records)
                    if (overlaps(b,bounds(r.plot))) out.push_back(r);
            }
            return;
        }
        for (auto& p:child) if (p) p->select(b,out,scan);
    }
    void count(SiteBox b,SiteCoverage& result) const noexcept {
        if (!overlaps(b,box)) return;
        if (encloses(b,box)) {
            result.cells+=total.cells;
            result.plots+=total.plots;
            return;
        }
        if (!records.empty()) {
            for (auto& row:records) {
                auto p=bounds(row.plot);
                if (!overlaps(b,p)) continue;
                result.cells+=length(b.x0,b.x1,p.x0,p.x1)*length(b.y0,b.y1,p.y0,p.y1);
                ++result.plots;
            }
            return;
        }
        for (auto& c:child) if (c) c->count(b,result);
    }
    const SiteRecord* find(SiteBox cell,I32 layer) const noexcept {
        if (!overlaps(box,cell)) return nullptr;
        for (auto& r:records)
            if (r.plot.layer==layer && overlaps(bounds(r.plot),cell)) return &r;
        for (auto& c:child) if (c) {
            if (auto* hit=c->find(cell,layer)) return hit;
        }
        return nullptr;
    }
    static std::size_t shared(const Node* a,const Node* b) noexcept {
        if (!a || !b) return 0;
        if (a==b) return a->pages;
        std::size_t n=0;
        for (unsigned k=0;k<4;++k) n+=shared(a->child[k].get(),b->child[k].get());
        return n;
    }
    static void diff(const Node* a,const Node* b,std::vector<SiteEdit>& result) {
        if (a==b) return;
        if (!(a?a:b)->records.empty()) {
            std::span<const SiteRecord> old_rows,new_rows;
            if (a) old_rows=a->records;
            if (b) new_rows=b->records;
            while (!old_rows.empty() || !new_rows.empty()) {
                if (new_rows.empty() || (!old_rows.empty() &&
                        old_rows.front().plot.id<new_rows.front().plot.id)) {
                    result.push_back({old_rows.front(),std::nullopt});
                    old_rows=old_rows.subspan(1);
                } else if (old_rows.empty() || new_rows.front().plot.id<old_rows.front().plot.id) {
                    result.push_back({std::nullopt,new_rows.front()});
                    new_rows=new_rows.subspan(1);
                } else {
                    if (old_rows.front()!=new_rows.front())
                        result.push_back({old_rows.front(),new_rows.front()});
                    old_rows=old_rows.subspan(1);
                    new_rows=new_rows.subspan(1);
                }
            }
            return;
        }
        for (unsigned k=0;k<4;++k)
            diff(a?a->child[k].get():nullptr,b?b->child[k].get():nullptr,result);
    }
};

SiteView SiteView::build(std::span<const SiteRecord> rows) {
    SiteView view;
    if (rows.empty()) return view;
    std::vector<Write> data;
    data.reserve(rows.size());
    for (auto& r:rows) data.push_back({key(r.plot),r.plot.id,&r});
    std::sort(data.begin(),data.end());
    view.root_=Node::patch(nullptr,depth,data);
    return view;
}
SiteView SiteView::changed(std::span<const SiteEdit> edits,bool reverse) const {
    if (edits.empty()) return *this;
    std::vector<Write> data;
    data.reserve(edits.size());
    for (auto& e:edits) {
        auto& a=reverse?e.after:e.before;
        auto& b=reverse?e.before:e.after;
        if (a && (!b || key(a->plot)!=key(b->plot)))
            data.push_back({key(a->plot),a->plot.id,nullptr});
        if (b) data.push_back({key(b->plot),b->plot.id,&*b});
    }
    std::sort(data.begin(),data.end());
    SiteView result;
    result.root_=Node::patch(root_.get(),depth,data);
    return result;
}
SiteScan SiteView::query(SiteBox box,std::vector<SiteRecord>& out) const {
    out.clear();
    SiteScan scan;
    if (root_ && !box.empty()) root_->select(box,out,scan);
    return scan;
}
SiteCoverage SiteView::coverage(SiteBox box) const noexcept {
    SiteCoverage result;
    if (root_ && !box.empty()) root_->count(box,result);
    return result;
}
std::optional<SiteRecord> SiteView::at(I32 x,I32 y,I32 layer) const noexcept {
    if (root_) {
        if (auto* hit=root_->find({x,y,x,y},layer)) return *hit;
    }
    return {};
}
std::vector<SiteEdit> SiteView::changes_from(const SiteView& previous) const {
    std::vector<SiteEdit> out;
    Node::diff(previous.root_.get(),root_.get(),out);
    std::sort(out.begin(),out.end(),[](auto& a,auto& b){return a.id()<b.id();});
    std::size_t n=0;
    for (auto& e:out) {
        if (n && out[n-1].id()==e.id()) {
            if (e.before) out[n-1].before=e.before;
            else out[n-1].after=e.after;
        } else out[n++]=e;
    }
    out.resize(n);
    return out;
}
std::size_t SiteView::pages() const noexcept {return root_?root_->pages:0;}
std::size_t SiteView::bytes() const noexcept {return root_?root_->bytes:0;}
std::size_t SiteView::shared_pages(const SiteView& other) const noexcept {
    return Node::shared(root_.get(),other.root_.get());
}
} // namespace meridian
