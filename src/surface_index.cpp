#include <meridian/surface_index.hpp>
#include "morton.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>

namespace meridian::planet {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U32 leaf=16;
struct Node {
    Vec center;
    double radius,largest,height;
    U32 flags,first,count,escape;
};
struct Bounds {
    Vec low{1,1,1},high{-1,-1,-1};
    double largest=0,height=0;
    U32 flags=0;
    void add(Vec p) noexcept {
        low={std::min(low.x,p.x),std::min(low.y,p.y),std::min(low.z,p.z)};
        high={std::max(high.x,p.x),std::max(high.y,p.y),std::max(high.z,p.z)};
    }
    void merge(const Bounds& b) noexcept {
        add(b.low);
        add(b.high);
        flags|=b.flags;
        largest=std::max(largest,b.largest);
        height=std::max(height,b.height);
    }
};
using detail::code;
bool nonnegative(double x) { return x>=0 && std::isfinite(x); }
struct Tree {
    std::vector<Anchor> points;
    std::vector<U32> ids;
    std::vector<Node> nodes;
    Tree()=default;
    explicit Tree(std::vector<Anchor> entries,bool normalized=false) {
        if (entries.size()>UINT32_MAX) throw std::length_error("too many spatial objects");
        struct Key { U64 code; U32 index; };
        std::vector<Key> keys;
        keys.reserve(entries.size());
        for (U32 i=0;i<entries.size();++i) {
            auto& a=entries[i];
            if (!nonnegative(a.radius_m) || !nonnegative(a.elevation_m))
                throw std::invalid_argument("invalid anchor dimensions");
            if (!normalized) a.direction=unit(a.direction);
            keys.push_back({code(a.direction),i});
        }
        std::sort(keys.begin(),keys.end(),[&](const Key& a,const Key& b){
            return a.code!=b.code?a.code<b.code:entries[a.index].id<entries[b.index].id;
        });
        points.reserve(keys.size());
        for (auto k:keys) points.push_back(entries[k.index]);
        ids.resize(points.size());
        std::iota(ids.begin(),ids.end(),0u);
        std::sort(ids.begin(),ids.end(),[&](U32 a,U32 b){return points[a].id<points[b].id;});
        for (std::size_t i=1;i<ids.size();++i)
            if (points[ids[i-1]].id==points[ids[i]].id)
                throw std::invalid_argument("duplicate spatial id");
        if (!points.empty()) {
            nodes.reserve(4*(points.size()/leaf+1));
            build(0,static_cast<U32>(points.size()));
        }
    }
    Bounds build(U32 first,U32 count) {
        const auto slot=nodes.size();
        nodes.emplace_back();
        Bounds b;
        if (count<=leaf) {
            for (U32 j=0;j<count;++j) {
                const auto& a=points[first+j];
                b.add(a.direction);
                b.flags|=a.category;
                b.largest=std::max(b.largest,a.radius_m);
                b.height=std::max(b.height,a.elevation_m);
            }
        } else {
            b=build(first,count/2);
            b.merge(build(first+count/2,count-count/2));
        }
        nodes[slot]={(b.low+b.high)*.5,length(b.high-b.low)*.5+1.e-14,b.largest,b.height,
                     b.flags,first,count<=leaf?count:0,static_cast<U32>(nodes.size())};
        return b;
    }
    U32 lookup(U64 id) const noexcept {
        auto it=std::lower_bound(ids.begin(),ids.end(),id,[&](U32 i,U64 value){
            return points[i].id<value;
        });
        return it!=ids.end() && points[*it].id==id?*it:UINT32_MAX;
    }
    std::size_t bytes() const noexcept {
        return points.capacity()*sizeof(Anchor)+ids.capacity()*sizeof(U32)+nodes.capacity()*sizeof(Node);
    }
};
bool hidden(std::span<const U64> bits,U32 i) noexcept {
    return !bits.empty() && ((bits[i/64]>>(i%64))&1);
}
}

struct SurfaceIndex::Impl {
    std::shared_ptr<const Tree> base;
    Tree overlay;
    std::vector<U64> mask;
    std::size_t removed=0,changed=0;
    U64 revision{};
    explicit Impl(std::shared_ptr<const Tree> tree,U64 version) : base(std::move(tree)),revision(version) {}
    template<class Check,class Test>
    QueryStats query(U32 categories,Check&& check,Test&& test) const {
        QueryStats stats;
        auto visit=[&](const Tree& tree,std::span<const U64> invis) {
            for (std::size_t i=0;i<tree.nodes.size();) {
                const auto& node=tree.nodes[i];
                ++stats.nodes;
                if (!(node.flags&categories) || !check(node)) { i=node.escape; continue; }
                for (U32 j=0;j<node.count;++j) {
                    auto slot=node.first+j;
                    const auto& obj=tree.points[slot];
                    if (!(obj.category&categories) || hidden(invis,slot)) continue;
                    ++stats.tested;
                    if (test(obj)) ++stats.matched;
                }
                ++i;
            }
        };
        visit(*base,mask);
        visit(overlay,{});
        return stats;
    }
};
SurfaceIndex::SurfaceIndex(std::vector<Anchor> entries,U64 revision)
    : impl_(std::make_shared<Impl>(std::make_shared<Tree>(std::move(entries)),revision)) {}
U64 SurfaceIndex::revision() const noexcept {return impl_->revision;}
SurfaceIndex::SurfaceIndex(std::shared_ptr<const Impl> p):impl_(std::move(p)) {}
std::size_t SurfaceIndex::size() const noexcept {
    return impl_->base->points.size()-impl_->removed+impl_->overlay.points.size();
}
std::size_t SurfaceIndex::pending_edits() const noexcept { return impl_->changed; }
std::size_t SurfaceIndex::bytes() const noexcept {
    return impl_->base->bytes()+impl_->overlay.bytes()+impl_->mask.capacity()*sizeof(U64);
}
const Anchor* SurfaceIndex::find(U64 id) const noexcept {
    auto i=impl_->overlay.lookup(id);
    if (i!=UINT32_MAX) return &impl_->overlay.points[i];
    i=impl_->base->lookup(id);
    return i==UINT32_MAX || hidden(impl_->mask,i)?nullptr:&impl_->base->points[i];
}
SurfaceIndex SurfaceIndex::edited(std::span<const Anchor> upserts,std::span<const U64> removals) const {
    if (upserts.empty() && removals.empty()) return *this;
    std::vector<U64> ids(removals.begin(),removals.end());
    for (auto id:removals) if (!find(id)) throw std::invalid_argument("unknown object");
    for (auto& item:upserts) ids.push_back(item.id);
    std::sort(ids.begin(),ids.end());
    if (std::adjacent_find(ids.begin(),ids.end())!=ids.end())
        throw std::invalid_argument("conflicting surface edits");
    if (revision()==UINT64_MAX) throw std::overflow_error("spatial revision exhausted");
    auto p=std::make_shared<Impl>(impl_->base,revision()+1);
    auto& base=*p->base;
    p->mask=impl_->mask;
    if (p->mask.empty()) p->mask.resize((base.points.size()+63)/64);
    p->removed=impl_->removed;
    for (auto id:ids) {
        auto i=base.lookup(id);
        if (i!=UINT32_MAX && !hidden(p->mask,i)) {
            p->mask[i/64]|=U64{1}<<(i%64);
            ++p->removed;
        }
    }
    std::vector<Anchor> fresh;
    fresh.reserve(impl_->overlay.points.size()+upserts.size());
    for (auto& a:impl_->overlay.points)
        if (!std::binary_search(ids.begin(),ids.end(),a.id)) fresh.push_back(a);
    for (auto a:upserts) {
        a.direction=unit(a.direction);
        fresh.push_back(a);
    }
    if (base.points.size()-p->removed+fresh.size()>UINT32_MAX)
        throw std::length_error("too many spatial objects");
    p->changed=p->removed;
    for (auto& a:fresh) if (base.lookup(a.id)==UINT32_MAX) ++p->changed;
    p->overlay=Tree(std::move(fresh),true);
    return SurfaceIndex(std::move(p));
}
SurfaceIndex SurfaceIndex::compacted() const {
    if (!pending_edits()) return *this;
    std::vector<Anchor> v;
    v.reserve(size());
    for (U32 i=0;i<impl_->base->points.size();++i)
        if (!hidden(impl_->mask,i)) v.push_back(impl_->base->points[i]);
    v.insert(v.end(),impl_->overlay.points.begin(),impl_->overlay.points.end());
    return SurfaceIndex(std::make_shared<Impl>(std::make_shared<Tree>(std::move(v),true),revision()));
}

QueryStats SurfaceIndex::visible(const Camera& c,Visibility f,std::vector<Sight>& out) const {
    if (!nonnegative(f.margin_px) || !nonnegative(f.min_radius_px))
        throw std::invalid_argument("invalid visibility threshold");
    out.clear();
    const auto scale=c.pixels_per_metre(),radius=c.radius(),sy=c.compression();
    const auto view=c.viewport();
    const auto& frame=c.frame();
    const auto half_width=(view.width*.5+f.margin_px)/scale;
    const auto half_height=(view.height*.5+f.margin_px)/scale;
    auto passes=[&](const Node& b) {
        if (b.largest*scale<f.min_radius_px || dot(frame.center(),b.center)<-b.radius)
            return false;
        const auto delta=b.center-frame.center();
        const auto padding=radius*b.radius+b.largest+2*b.height;
        return std::abs(dot(delta,frame.right())*radius)<=half_width+padding &&
            std::abs(dot(delta,frame.up())*radius*sy)<=half_height+padding;
    };
    auto project=[&](const Anchor& obj) {
        const auto extent=obj.radius_m*scale;
        if (extent<f.min_radius_px) return false;
        auto p=c.project(obj.direction,obj.elevation_m);
        const auto m=extent+f.margin_px;
        if (p.facing<0 || p.pixel.x< -m || p.pixel.x>=view.width+m ||
            p.pixel.y< -m || p.pixel.y>=view.height+m) return false;
        out.push_back({obj.id,p.pixel,extent});
        return true;
    };
    auto stats=impl_->query(f.mask,passes,project);
    std::sort(out.begin(),out.end(),[](auto& a,auto& b){return a.id<b.id;});
    return stats;
}
QueryStats SurfaceIndex::nearby(Vec direction,double arc,double planet,U32 mask,std::vector<U64>& out) const {
    if (!nonnegative(arc) || !nonnegative(planet) || !planet)
        throw std::invalid_argument("invalid surface distance");
    const auto focus=unit(direction);
    const double chord=2*std::sin(.5*std::min(std::numbers::pi,arc/planet))+2.e-15;
    out.clear();
    auto passes=[&](const Node& b) {
        auto d=b.center-focus;
        return dot(d,d)<=(chord+b.radius)*(chord+b.radius);
    };
    auto exact=[&](const Anchor& obj) {
        auto d=obj.direction-focus;
        if (dot(d,d)>chord*chord) return false;
        out.push_back(obj.id);
        return true;
    };
    auto stats=impl_->query(mask,passes,exact);
    std::sort(out.begin(),out.end());
    return stats;
}

QueryStats SurfaceIndex::nearest(Vec direction,std::size_t k,double planet,U32 mask,
                                 std::vector<NearestAnchor>& out) const {
    if (!nonnegative(planet) || !planet || planet>std::numeric_limits<double>::max()/std::numbers::pi)
        throw std::invalid_argument("invalid planet radius");
    const auto focus=unit(direction);
    out.clear();
    if (!k || !mask || !size()) return {};
    // Reuse output storage for a bounded max heap. No trigonometry in the
    // inner loop, and the current worst distance bounds both trees.
    const auto less=[](NearestAnchor a,NearestAnchor b) {
        return a.arc_m==b.arc_m?a.id<b.id:a.arc_m<b.arc_m;
    };
    double cutoff=2.0;
    auto candidate=[&](const Anchor& obj) {
        const auto d=obj.direction-focus;
        const NearestAnchor item{obj.id,dot(d,d)};
        if (out.size()==k) {
            if (!less(item,out.front())) return false;
            std::pop_heap(out.begin(),out.end(),less);
            out.pop_back();
        }
        out.push_back(item);
        std::push_heap(out.begin(),out.end(),less);
        if (out.size()==k) cutoff=std::sqrt(out.front().arc_m);
        return true;
    };
    QueryStats stats;
    // Visit the closer sibling first. The implicit binary tree has depth
    // at most 32. Once the heap fills, even large subtrees can be excluded
    // without visiting their first leaf. Ties must not prune an equal id.
    const auto visit=[&](const Tree& tree,std::span<const U64> invisible) {
        if (tree.nodes.empty()) return;
        const auto distance=[&](U32 i) {
            const auto d=tree.nodes[i].center-focus;
            return dot(d,d);
        };
        auto search=[&](auto&& self,U32 index,double d2)->void {
            const auto& node=tree.nodes[index];
            ++stats.nodes;
            const auto r=node.radius+cutoff;
            if (!(node.flags&mask) || (out.size()==k && d2>r*r)) return;
            if (!node.count) {
                const auto left=index+1,right=tree.nodes[left].escape;
                const auto a=distance(left),b=distance(right);
                if (a<b) {self(self,left,a);self(self,right,b);}
                else {self(self,right,b);self(self,left,a);}
                return;
            }
            for (U32 j=0;j<node.count;++j) {
                const auto i=node.first+j;
                const auto& p=tree.points[i];
                if (!(p.category&mask) || hidden(invisible,i)) continue;
                ++stats.tested;
                candidate(p);
            }
        };
        search(search,0,distance(0));
    };
    visit(*impl_->base,impl_->mask);
    visit(impl_->overlay,{});
    std::sort_heap(out.begin(),out.end(),less);
    for (auto& entry:out)
        entry.arc_m=planet*2.0*std::asin(std::min(1.0,0.5*std::sqrt(entry.arc_m)));
    stats.matched=out.size();
    return stats;
}
QueryStats SurfaceIndex::region(std::span<const SurfacePlane> planes,U32 mask,std::vector<U64>& out) const {
    struct Test {Vec normal;double minimum,chord;};
    std::vector<Test> tests;
    tests.reserve(planes.size());
    for (auto h:planes) {
        if (!(h.minimum>=-1 && h.minimum<=1)) throw std::invalid_argument("invalid cap threshold");
        tests.push_back({unit(h.normal),h.minimum-2.e-15,std::sqrt(2.-2.*h.minimum+1.e-14)});
    }
    out.clear();
    auto inside=[&](Vec center,double radius) {
        for (auto& h:tests) {
            if (dot(h.normal,center)+radius<h.minimum) return false;
            if (radius && h.minimum>.9) {
                const auto d=center-h.normal;
                const auto r=radius+h.chord;
                if (dot(d,d)>r*r) return false;
            }
        }
        return true;
    };
    auto stats=impl_->query(mask,[&](const Node& b){return inside(b.center,b.radius);},[&](const Anchor& a) {
        if (!inside(a.direction,0)) return false;
        out.push_back(a.id);
        return true;
    });
    std::sort(out.begin(),out.end());
    return stats;
}
} // namespace meridian::planet
