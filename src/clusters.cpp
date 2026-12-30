#include <meridian/clusters.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace meridian::pixels {
namespace {
constexpr std::uint32_t absent=UINT32_MAX;
constexpr std::uint32_t limit=1u<<29;
// Each cell stores its own group id plus one, and the occupancy bits
// of its 3x3 neighborhood. Keep at most 4 MiB of dense cell storage.
constexpr std::uint32_t max_cells=1u<<20,index_bits=23,index_mask=(1u<<index_bits)-1;
}
std::uint32_t Clusters::bucket(std::int32_t x,std::int32_t y) const noexcept {
    auto k=static_cast<std::uint32_t>(x)*0x9e3779b1u+
        static_cast<std::uint32_t>(y)*0x85ebca77u;
    return (k^(k>>16))&static_cast<std::uint32_t>(buckets_.size()-1);
}
void Clusters::reserve(std::uint32_t n) {
    if (n>limit) throw std::length_error("too many screen groups");
    const auto size=std::bit_ceil(std::max(32u,2*n));
    if (buckets_.size()>=size) return;
    groups_.reserve(size/2);
    links_.reserve(size/2);
    buckets_.assign(size,absent);
    for (std::uint32_t i=0;i<links_.size();++i) {
        auto& link=links_[i];
        auto& slot=buckets_[bucket(link.x,link.y)];
        link.next=slot;
        slot=i;
    }
}
void Clusters::begin(double x,double y) {
    if (!(x>0 && y>0 && std::isfinite(x) && std::isfinite(y)))
        throw std::invalid_argument("invalid pixel spacing");
    dx_=x;
    dy_=y;
    count_=0;
    pitch_=0;
    groups_.clear();
    links_.clear();
    if (buckets_.empty()) reserve(16);
    else std::fill(buckets_.begin(),buckets_.end(),absent);
}
bool Clusters::begin_view(double dx,double dy,std::uint32_t width,std::uint32_t height,double margin) {
    if (!(margin>=0 && std::isfinite(margin))) throw std::invalid_argument("invalid group margin");
    begin(dx,dy);
    if (!width || !height) return false;
    // One spare cell around the entire grid keeps the neighbor loop
    // branch-free. Also include points on the exact upper boundary.
    const auto x=std::ceil(margin/dx),y=std::ceil(margin/dy);
    const auto w=x+std::floor((width+margin)/dx)+3.;
    const auto h=y+std::floor((height+margin)/dy)+3.;
    if (!(w*h<=max_cells)) return false;
    const auto stride=static_cast<std::int32_t>(w);
    cells_.assign(static_cast<std::size_t>(w*h),0u);
    left_=static_cast<std::int32_t>(x)+1;
    top_=static_cast<std::int32_t>(y)+1;
    rows_=static_cast<std::int32_t>(h);
    offsets_={-stride-1,-stride,-stride+1,-1,0,1,stride-1,stride,stride+1};
    pitch_=stride;
    return true;
}
void Clusters::fallback() {
    reserve(static_cast<std::uint32_t>(groups_.size()+1));
    for (std::uint32_t k=0;k<groups_.size();++k) {
        const auto ix=static_cast<std::int32_t>(std::floor(groups_[k].x/dx_));
        const auto iy=static_cast<std::int32_t>(std::floor(groups_[k].y/dy_));
        auto& head=buckets_[bucket(ix,iy)];
        links_.push_back({ix,iy,head});
        head=k;
    }
    pitch_=0;
}
std::uint32_t Clusters::add(double x,double y,std::uint32_t key) {
    if (!dx_) throw std::logic_error("begin screen groups first");
    const auto u=x/dx_,v=y/dy_;
    if (!(std::abs(u)<1.e9 && std::abs(v)<1.e9))
        throw std::invalid_argument("point outside grouping range");
    if (count_==UINT32_MAX) throw std::length_error("too many submitted points");
    const auto ix=static_cast<std::int32_t>(std::floor(u)),iy=static_cast<std::int32_t>(std::floor(v));
    std::uint32_t nearest=absent;
    double best=2.;
    auto consider=[&](std::uint32_t k) {
        auto a=std::abs(x-groups_[k].x),b=std::abs(y-groups_[k].y);
        if (a>=dx_ || b>=dy_) return;
        a/=dx_; b/=dy_;
        const auto d=a*a+b*b;
        if (d<best || (d==best && k<nearest)) {
            nearest=k;
            best=d;
        }
    };
    if (pitch_) {
        const auto a=ix+left_,b=iy+top_;
        if (a>0 && a<pitch_-1 && b>0 && b<rows_-1) {
            auto* cell=cells_.data()+b*pitch_+a;
            for (auto bits=*cell>>index_bits;bits;bits&=bits-1) {
                auto off=offsets_[std::countr_zero(bits)];
                consider((cell[off]&index_mask)-1);
            }
            if (nearest!=absent) {
                ++groups_[nearest].count;
                ++count_;
                return nearest;
            }
            if (!(*cell&index_mask)) {
                auto k=static_cast<std::uint32_t>(groups_.size());
                groups_.push_back({x,y,key,1});
                *cell|=k+1;
                for (std::uint32_t i=0;i<9;++i) cell[-offsets_[i]]|=1u<<(index_bits+i);
                ++count_;
                return k;
            }
            // Roundoff may place distinct representatives a full spacing
            // apart in one cell. The general index permits multiple entries.
        }
        fallback();
    }
    for (auto j=iy-1;j<=iy+1;++j) for (auto i=ix-1;i<=ix+1;++i) {
        for (auto k=buckets_[bucket(i,j)];k!=absent;k=links_[k].next) {
            if (links_[k].x!=i || links_[k].y!=j) continue;
            consider(k);
        }
    }
    if (nearest!=absent) {
        ++groups_[nearest].count;
        ++count_;
        return nearest;
    }
    const auto index=static_cast<std::uint32_t>(groups_.size());
    if (index>=buckets_.size()/2) reserve(index+1);
    auto& head=buckets_[bucket(ix,iy)];
    groups_.push_back({x,y,key,1});
    links_.push_back({ix,iy,head});
    head=index;
    ++count_;
    return index;
}
} // namespace meridian::pixels
