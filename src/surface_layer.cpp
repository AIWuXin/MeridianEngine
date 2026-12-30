#include <meridian/surface_layer.hpp>
#include "morton.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace meridian::planet {
namespace layer_detail {
using Key=std::uint64_t;
using Value=std::uint32_t;
constexpr std::size_t page_size=256;

struct Band {
    Key begin,end;
    explicit Band(Cell c) {
        if (!c.valid()) throw std::invalid_argument("invalid surface layer cell");
        begin=detail::first_leaf(c);
        end=begin+(Key{1}<<(2*(28-c.level)));
    }
};

struct Entry {
    LayerRun run;
    Key subtotal; // Nonzero leaves through this run within its page.
};
struct Page {
    std::vector<Entry> items;
    explicit Page(std::span<const LayerRun> rows) {
        items.reserve(rows.size());
        Key sum=0;
        for (auto row:rows) items.push_back({row,sum+=row.end-row.begin});
    }
};
struct Ref {
    Key end,prior;
    std::shared_ptr<const Page> page;
};
struct Index {
    std::vector<Ref> refs;
    Key marked{};
    std::size_t count{};
    void attach(const std::shared_ptr<const Page>& page) {
        const auto& items=page->items;
        refs.push_back({items.back().run.end,marked,page});
        count+=items.size();
        marked+=items.back().subtotal;
    }
    // One directory lookup and one binary search within a page.
    struct Position {
        const LayerRun* run;
        Key before; // Marked leaves strictly before the queried key.
    };
    Position find(Key key) const noexcept {
        auto page=std::upper_bound(refs.begin(),refs.end(),key,
            [](Key at,const Ref& p){return at<p.end;});
        if (page==refs.end()) return {nullptr,marked};
        const auto& rows=page->page->items;
        auto it=std::upper_bound(rows.begin(),rows.end(),key,
            [](Key at,const Entry& e){return at<e.run.end;});
        const auto to_go=it->run.end-std::max(it->run.begin,key);
        return {&it->run,page->prior+it->subtotal-to_go};
    }
    Value point(Key key) const noexcept {
        const auto r=find(key).run;
        return r && r->begin<=key?r->value:0;
    }
    static std::optional<Value> single(Position pos,Key lo,Key hi) noexcept {
        if (!pos.run || pos.run->begin>=hi) return 0;
        if (pos.run->begin<=lo && pos.run->end>=hi) return pos.run->value;
        return {};
    }
    LayerSample query(Key lo,Key hi) const noexcept {
        const auto first=find(lo);
        const auto leaves=hi-lo;
        if (auto one=single(first,lo,hi)) return {*one?leaves:0,leaves,*one,true};
        // At the center of a quadtree cell both u and v are exactly 1/2.
        // Each rounds up into quadrant 3, then chooses its first leaf.
        return {find(hi).before-first.before,leaves,point(lo+3*(leaves/4)),false};
    }
};

struct Cursor {
    const std::vector<Ref>& refs;
    std::size_t block{},row{};
    bool valid() const noexcept {return block<refs.size();}
    const Ref& ref() const noexcept {return refs[block];}
    const LayerRun& current() const noexcept {return ref().page->items[row].run;}
    void skip_page() noexcept {++block;row=0;}
    void next() noexcept {
        if (++row==ref().page->items.size()) skip_page();
    }
    bool same_page(const Cursor& other) const noexcept {
        return !row && !other.row && valid() && other.valid() && ref().page==other.ref().page;
    }
    std::pair<Key,Value> until(Key pos) const noexcept {
        if (!valid()) return {SurfaceLayer::end_key,0};
        const auto& run=current();
        if (pos<run.begin) return {run.begin,0};
        return {run.end,run.value};
    }
};

// Build canonical runs while copying only the pages touched by a change
// or a boundary merge. The directory stores absolute totals, so changing
// an earlier page does not force rewriting later payloads.
class Output {
    std::vector<LayerRun> tail_;
    Index index_;
    bool joins(const LayerRun& next) const noexcept {
        if (tail_.empty() && index_.refs.empty()) return false;
        const auto& last=tail_.empty()?index_.refs.back().page->items.back().run:tail_.back();
        return last.end==next.begin && last.value==next.value;
    }
    void pull() {
        auto page=std::move(index_.refs.back().page);
        index_.marked=index_.refs.back().prior;
        index_.count-=page->items.size();
        index_.refs.pop_back();
        for (auto& item:page->items) tail_.push_back(item.run);
    }
    void flush() {
        if (tail_.empty()) return;
        const std::span<const LayerRun> all(tail_);
        if (all.size()<=page_size) index_.attach(std::make_shared<Page>(all));
        else {
            auto split=all.size()/2;
            index_.attach(std::make_shared<Page>(all.first(split)));
            index_.attach(std::make_shared<Page>(all.subspan(split)));
        }
        tail_.clear();
    }
public:
    explicit Output(std::size_t hint) {index_.refs.reserve(hint);}
    void emit(LayerRun run) {
        if (!run.value || run.begin==run.end) return;
        if (joins(run)) {
            if (tail_.empty()) pull();
            tail_.back().end=run.end;
            return;
        }
        if (tail_.empty() && !index_.refs.empty() &&
                index_.refs.back().page->items.size()<page_size/2) pull();
        if (tail_.size()==2*page_size) {
            index_.attach(std::make_shared<Page>(std::span<const LayerRun>(tail_).first(page_size)));
            tail_.erase(tail_.begin(),tail_.begin()+page_size);
        }
        tail_.push_back(run);
    }
    void reuse(const Ref& ref) {
        if (joins(ref.page->items.front().run) || (!tail_.empty() && tail_.size()<page_size/2)) {
            for (auto& entry:ref.page->items) emit(entry.run);
        } else {
            flush();
            index_.attach(ref.page);
        }
    }
    Index finish() {
        flush();
        return std::move(index_);
    }
};

// Quadtree cells are either nested or disjoint. In Morton order a stack
// only needs the currently winning ancestors. An earlier child hidden
// by a later parent is skipped, but its own later descendants can win.
template<class Sink>
void flatten(std::span<const LayerWrite> writes,Sink emit) {
    struct Brush { LayerRun run; std::size_t order; };
    std::vector<Brush> input;
    input.reserve(writes.size());
    for (auto w:writes) {
        Band b(w.cell);
        input.push_back({{b.begin,b.end,w.value},input.size()});
    }
    std::sort(input.begin(),input.end(),[](const Brush& a,const Brush& b) {
        if (a.run.begin!=b.run.begin) return a.run.begin<b.run.begin;
        if (a.run.end!=b.run.end) return a.run.end>b.run.end;
        return a.order<b.order;
    });
    std::vector<Brush> active;
    active.reserve(29);
    Key cursor=0;
    auto finish=[&](Key stop) {
        while (!active.empty() && active.back().run.end<=stop) {
            const auto run=active.back().run;
            active.pop_back();
            if (cursor<run.end) emit(LayerRun{cursor,run.end,run.value});
            cursor=run.end;
        }
    };
    for (auto b:input) {
        finish(b.run.begin);
        if (!active.empty()) {
            auto prev=active.back();
            if (prev.order>b.order) continue;
            if (cursor<b.run.begin) emit(LayerRun{cursor,b.run.begin,prev.run.value});
            if (prev.run.begin==b.run.begin && prev.run.end==b.run.end) active.pop_back();
        }
        cursor=b.run.begin;
        active.push_back(b);
    }
    finish(SurfaceLayer::end_key);
}

Index replace(const Index& prior,std::span<const LayerWrite> writes) {
    Cursor old{prior.refs};
    Output out(prior.refs.size());
    Key consumed=0;
    auto apply=[&](LayerRun paint) {
        while (old.valid() && old.current().begin<paint.end) {
            const auto r=old.current();
            if (!old.row && r.begin>=consumed) {
                if (old.ref().end<=paint.begin) {
                    out.reuse(old.ref());
                    old.skip_page();
                    continue;
                }
                if (r.begin>=paint.begin && old.ref().end<=paint.end) {
                    old.skip_page();
                    continue;
                }
            }
            const auto start=std::max(r.begin,consumed);
            if (start<paint.begin) out.emit({start,std::min(r.end,paint.begin),r.value});
            if (r.end>paint.end) break;
            old.next();
        }
        out.emit(paint);
        consumed=paint.end;
    };
    flatten(writes,apply);
    apply({SurfaceLayer::end_key,SurfaceLayer::end_key,0});
    return out.finish();
}
} // namespace layer_detail

bool cover_cap(Vec direction,double radians,std::uint8_t level,std::uint32_t max_cells,
               std::vector<Cell>& out) {
    constexpr auto pi=std::numbers::pi;
    if (!(radians>0 && radians<=pi) || level>28)
        throw std::invalid_argument("invalid brush radius or level");
    // Test against the smaller cap. Chord differences remain well
    // conditioned for both tiny marks and tiny holes near the antipode.
    const auto inverse=radians>pi*.5;
    const auto center=unit(inverse?-direction:direction);
    const auto limit=2*std::sin((inverse?pi-radians:radians)*.5);
    out.clear();
    // While descending, at most 3 entries per ancestor can still merge.
    const auto working=std::uint64_t{max_cells}+3u*level;
    auto visit=[&](auto& self,Cell c)->bool {
        const auto d=length(c.sample()-center);
        bool accept;
        if (c.level==level) accept=inverse?d>=limit:d<=limit;
        else {
            // Normalizing the face square never lengthens a segment.
            const auto h=std::numbers::sqrt2/(1u<<c.level)+1.e-13;
            if (d>limit+h) accept=inverse;
            else if (d+h<limit) accept=!inverse;
            else {
                const auto begin=out.size();
                for (const auto& child:c.children()) if (!self(self,child)) return false;
                if (out.size()!=begin+4) return true;
                for (std::size_t i=begin;i<out.size();++i)
                    if (out[i].level!=c.level+1) return true;
                out.resize(begin);
                accept=true;
            }
        }
        if (accept) out.push_back(c);
        return out.size()<=working;
    };
    for (unsigned f=0;f<6;++f) {
        if (!visit(visit,{static_cast<Face>(f),0,0,0}) || out.size()>max_cells) {
            out.clear();
            return false;
        }
    }
    return true;
}

struct SurfaceLayer::Data : layer_detail::Index {
    Data()=default;
    explicit Data(layer_detail::Index table) : Index(std::move(table)) {}
};
SurfaceLayer::SurfaceLayer() : data_(std::make_shared<const Data>()) {}
SurfaceLayer::SurfaceLayer(std::shared_ptr<const Data> data) : data_(std::move(data)) {}
SurfaceLayer SurfaceLayer::painted(std::span<const LayerWrite> writes) const {
    if (writes.empty()) return *this;
    return SurfaceLayer(std::make_shared<const Data>(layer_detail::replace(*data_,writes)));
}
std::uint32_t SurfaceLayer::at(Vec direction) const {return data_->point(detail::code(direction));}
std::optional<std::uint32_t> SurfaceLayer::uniform(Cell area) const {
    layer_detail::Band b(area);
    return Data::single(data_->find(b.begin),b.begin,b.end);
}
LayerSample SurfaceLayer::sample(Cell area) const {
    layer_detail::Band b(area);
    return data_->query(b.begin,b.end);
}
void SurfaceLayer::raster(Cell area,std::uint8_t depth,std::span<LayerSample> out) const {
    using Key=layer_detail::Key;
    layer_detail::Band b(area);
    if (depth>28-area.level || out.size()!=(Key{1}<<(2*depth)))
        throw std::invalid_argument("invalid surface raster dimensions");
    const auto pitch=std::size_t{1}<<depth;
    const auto leaves=(b.end-b.begin)>>(2*depth);
    auto fill=[&](auto& self,Key lo,Key span,std::size_t side,std::size_t base)->void {
        if (side==1) {
            out[base]=data_->query(lo,lo+span);
            return;
        }
        if (auto v=Data::single(data_->find(lo),lo,lo+span)) {
            LayerSample fill_value{*v?leaves:0,leaves,*v,true};
            for (std::size_t j=0;j<side;++j)
                std::fill_n(out.data()+base+j*pitch,side,fill_value);
            return;
        }
        const auto half=side/2;
        for (std::size_t i=0;i<4;++i)
            self(self,lo+i*(span/4),span/4,half,base+(i%2)*half+(i/2)*half*pitch);
    };
    fill(fill,b.begin,b.end-b.begin,pitch,0);
}
TileChanges SurfaceLayer::changes_from(const SurfaceLayer& previous) const {
    TileChanges diff;
    if (data_==previous.data_) return diff;
    layer_detail::Cursor a{previous.data_->refs},b{data_->refs};
    layer_detail::Key pos=0;
    while (a.valid() || b.valid()) {
        if (a.same_page(b)) {
            pos=a.ref().end;
            a.skip_page();
            b.skip_page();
            continue;
        }
        const auto [before,x]=a.until(pos);
        const auto [after,y]=b.until(pos);
        const auto next=std::min(before,after);
        if (x!=y) {
            auto& ranges=diff.intervals_;
            if (!ranges.empty() && ranges.back().end==pos) ranges.back().end=next;
            else ranges.push_back({pos,next});
        }
        pos=next;
        if (a.valid() && pos==a.current().end) a.next();
        if (b.valid() && pos==b.current().end) b.next();
    }
    return diff;
}
std::size_t SurfaceLayer::runs() const noexcept {return data_->count;}
std::size_t SurfaceLayer::pages() const noexcept {return data_->refs.size();}
std::size_t SurfaceLayer::shared_pages(const SurfaceLayer& other) const noexcept {
    const auto& a=data_->refs;
    const auto& b=other.data_->refs;
    std::size_t count=0,i=0,j=0;
    while (i<a.size() && j<b.size()) {
        if (a[i].end<b[j].end) ++i;
        else if (a[i].end>b[j].end) ++j;
        else {
            count+=a[i].page==b[j].page;
            ++i;
            ++j;
        }
    }
    return count;
}
std::size_t SurfaceLayer::bytes() const noexcept {
    auto bytes=sizeof(Data)+data_->refs.capacity()*sizeof(layer_detail::Ref);
    for (const auto& ref:data_->refs)
        bytes+=sizeof(layer_detail::Page)+ref.page->items.capacity()*sizeof(layer_detail::Entry);
    return bytes;
}
std::vector<LayerRun> SurfaceLayer::snapshot() const {
    std::vector<LayerRun> out;
    out.reserve(runs());
    for (auto& ref:data_->refs) for (auto& e:ref.page->items) out.push_back(e.run);
    return out;
}
SurfaceLayer SurfaceLayer::from_runs(std::span<const LayerRun> runs) {
    LayerRun previous{};
    for (auto r:runs) {
        if (!r.value || r.begin>=r.end || r.end>end_key || r.begin<previous.end ||
                (previous.end==r.begin && r.value==previous.value))
            throw std::invalid_argument("noncanonical surface layer");
        previous=r;
    }
    layer_detail::Output out(runs.size()/layer_detail::page_size);
    for (auto r:runs) out.emit(r);
    return SurfaceLayer(std::make_shared<const Data>(out.finish()));
}
} // namespace meridian::planet
