#include <meridian/pixels.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <tuple>

namespace meridian::pixels {
bool Cutaway::valid() const noexcept {
    const float range=outer*outer-inner*inner;
    return std::isfinite(x) && std::isfinite(y) && inner>=0 && outer>inner &&
        std::isfinite(range) && range>0 && std::isfinite(1.f/range) &&
        cell>=1 && std::isfinite(cell) && minimum>=0 && minimum<=1;
}
bool Cutaway::covers(Order o) const noexcept {
    return std::tie(o.layer,o.depth,o.id)>std::tie(after.layer,after.depth,after.id);
}
float Cutaway::opacity(float px,float py) const noexcept {
    const auto step=1.f/cell;
    const auto dx=(std::floor((px-x)*step)+.5f)*cell;
    const auto dy=(std::floor((py-y)*step)+.5f)*cell;
    const float start=inner*inner;
    const auto t=std::clamp((dx*dx+dy*dy-start)*(1.f/(outer*outer-start)),0.f,1.f);
    return minimum+(1.f-minimum)*(t*t*(3.f-2.f*t));
}
void Batch::begin(std::uint32_t w, std::uint32_t h) {
    if (!w || !h) throw std::invalid_argument("empty pixel viewport");
    width_ = w;
    height_ = h;
    submitted_ = 0;
    cutaway_.reset();
    items_.clear();
    reordered_ = false;
    instances_.clear();
}
void Batch::reserve(std::size_t count) {
    items_.reserve(count);
    instances_.reserve(count);
    sorted_.reserve(count);
}
bool Batch::add(const Sprite& s) {
    if (!width_) throw std::logic_error("missing Batch::begin");
    auto r = s.region.texels;
    auto x = s.x - s.region.pivot_x*s.scale_x;
    auto y = s.y - s.region.pivot_y*s.scale_y;
    const float w = static_cast<float>(r.width)*s.scale_x;
    const float h = static_cast<float>(r.height)*s.scale_y;
    if (!(w > 0 && h > 0 && s.opacity >= 0 && s.opacity <= 1) ||
            !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(w) || !std::isfinite(h))
        throw std::invalid_argument("invalid sprite geometry");
    if (s.snap) { x = std::round(x); y = std::round(y); }
    cutaway_.reset();
    ++submitted_;
    if (s.opacity == 0 || x+w <= 0 || y+h <= 0 ||
        x >= static_cast<float>(width_) || y >= static_cast<float>(height_)) return false;
    if (instances_.size() == UINT32_MAX) throw std::length_error("sprite count");
    auto i = static_cast<std::uint32_t>(instances_.size());
    instances_.push_back({x,y,w,h,r,s.palette,s.opacity});
    items_.push_back({s.order,i,s.token});
    return true;
}
bool Batch::packed_order() {
    // Pack the observed ranges, not truncated fields. A town typically
    // needs 2 layer bits, 18 depth bits and 17 id bits. Retain the slot
    // as an index and use stable scatters to preserve submission ties.
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    Order lo=items_.front().order,hi=lo;
    const auto first_id=lo.id;
    U64 varying=0;
    for (auto& item:items_) {
        const auto& a=item.order;
        lo.layer=std::min(lo.layer,a.layer);hi.layer=std::max(hi.layer,a.layer);
        lo.depth=std::min(lo.depth,a.depth);hi.depth=std::max(hi.depth,a.depth);
        lo.id=std::min(lo.id,a.id);hi.id=std::max(hi.id,a.id);
        varying|=first_id^a.id;
    }
    const auto n=static_cast<U32>(items_.size());
    const auto slot_bits=static_cast<unsigned>(std::bit_width(n-1));
    auto id_bits=static_cast<unsigned>(std::bit_width(hi.id-lo.id));
    const auto depth_bits=static_cast<unsigned>(std::bit_width(U32(hi.depth)-U32(lo.depth)));
    const auto layer_bits=static_cast<unsigned>(std::bit_width(hi.layer-lo.layer));
    const auto fixed_bits=slot_bits+depth_bits+layer_bits;
    if (fixed_bits>64) return false;
    // Mixed batches often use the high bits for an object category and
    // the low bits for a serial. Close the largest constant gap only if
    // range coding cannot fit. Removing equal bits preserves unsigned
    // order, including when those bits are set instead of clear.
    U64 low_mask=0,high_mask=0;
    unsigned gap=0;
    if (id_bits+fixed_bits>64) {
        const auto width=static_cast<unsigned>(std::bit_width(varying));
        unsigned run=0,at=0;
        for (unsigned bit=0;bit<width;++bit) {
            if ((varying>>bit)&1) run=0;
            else if (++run>gap) {gap=run;at=bit+1-run;}
        }
        id_bits=width-gap;
        if (id_bits+fixed_bits>64) return false;
        low_mask=(U64{1}<<at)-1;
        high_mask=varying&~low_mask;
    }
    const auto bits=depth_bits+layer_bits+id_bits;
    constexpr unsigned digit=10,radix=1u<<digit;
    const auto rounds=(bits+digit-1)/digit;
    order_keys_.resize(n);
    scratch_.resize(n);
    offsets_.assign(rounds*radix,0);
    for (U32 i=0;i<n;++i) {
        const auto a=items_[i].order;
        U64 key=a.layer-lo.layer;
        key=(key<<depth_bits)|(U32(a.depth)-U32(lo.depth));
        const auto id=gap?((a.id&low_mask)|((a.id&high_mask)>>gap)):(a.id-lo.id);
        key=(key<<id_bits)|id;
        order_keys_[i]=(key<<slot_bits)|i;
        for (unsigned round=0;round<rounds;++round,key>>=digit)
            ++offsets_[round*radix+(key&(radix-1))];
    }
    for (unsigned round=0;round<rounds;++round) {
        auto* next=offsets_.data()+round*radix;
        U32 total=0;
        for (unsigned k=0;k<radix;++k) {
            const auto count=next[k];
            next[k]=total;
            total+=count;
        }
        const auto shift=slot_bits+round*digit;
        for (const auto key:order_keys_) scratch_[next[(key>>shift)&(radix-1)]++]=key;
        order_keys_.swap(scratch_);
    }
    const auto mask=(U64{1}<<slot_bits)-1;
    for (U32 i=0;i<n;++i) sorted_[i]=instances_[order_keys_[i]&mask];
    return true;
}
std::span<const Instance> Batch::finish() {
    cutaway_.reset();
    auto key = [](const Item& i) {
        return std::tie(i.order.layer,i.order.depth,i.order.id,i.slot);
    };
    auto less = [&](const Item& a, const Item& b) { return key(a) < key(b); };
    if (!reordered_ && std::is_sorted(items_.begin(),items_.end(),less)) return instances_;
    sorted_.resize(items_.size());

    // Dense crowds generally arrive in identity order on a single layer,
    // with a modest number of screen depth rows. Stable counting scatter
    // handles this in O(n + rows) without changing ties. Detect common
    // fixed-point low bits before sizing the histogram. Other inputs use
    // the full comparator and arbitrary signed depths.
    if (!reordered_ && items_.size() >= 128) {
        const Order first = items_.front().order;
        auto lo = first.depth, hi = first.depth;
        auto last = first.id;
        bool monotone = true;
        std::uint32_t changing = 0;
        for (const auto& item : items_) {
            const auto o = item.order;
            if (o.layer != first.layer || o.id < last) { monotone = false; break; }
            lo = std::min(lo,o.depth);
            hi = std::max(hi,o.depth);
            changing |= static_cast<std::uint32_t>(o.depth ^ first.depth);
            last = o.id;
        }
        if (monotone && changing) {
            const auto shift = std::countr_zero(changing);
            const auto row = [=](std::int32_t d) {
                return (static_cast<std::uint32_t>(d)-static_cast<std::uint32_t>(lo)) >> shift;
            };
            const auto range = row(hi);
            if (range < 65536 && range <= items_.size()*4) {
                offsets_.assign(range+1,0u);
                for (const auto& item : items_) ++offsets_[row(item.order.depth)];
                std::uint32_t base = 0;
                for (auto& offset : offsets_) {
                    const auto n = offset;
                    offset = base;
                    base += n;
                }
                for (const auto& item : items_)
                    sorted_[offsets_[row(item.order.depth)]++] = instances_[item.slot];
                return sorted_;
            }
        }
    }
    if (!reordered_ && items_.size()>=2048 && packed_order()) return sorted_;
    std::sort(items_.begin(),items_.end(),less);
    reordered_ = true;
    for (std::size_t i = 0; i < items_.size(); ++i)
        sorted_[i] = instances_[items_[i].slot];
    return sorted_;
}

CutawayPass Batch::finish(Cutaway mask) {
    if (!mask.valid()) throw std::invalid_argument("invalid cutaway");
    const auto ordered=finish();
    cutaway_=mask;
    // Some sorting paths scatter instances without reordering items_.
    // Counting is independent of that choice, including equal-ID ties.
    std::uint32_t first=0;
    for (const auto& item:items_) first+=!mask.covers(item.order);
    return {ordered,first,mask};
}

std::optional<Hit> Batch::pick(std::uint32_t x,std::uint32_t y,AtlasView atlas,float threshold) const {
    if (!(threshold>0 && threshold<=1) || !atlas.width || !atlas.height ||
            std::uint64_t{atlas.width}*atlas.height!=atlas.indices.size())
        throw std::invalid_argument("invalid selection parameters");
    if (x>=width_ || y>=height_) return std::nullopt;
    const auto px=static_cast<float>(x)+.5f,py=static_cast<float>(y)+.5f;
    std::optional<Hit> best;
    std::uint32_t prior=0;
    for (const auto& item:items_) {
        if (!item.token) continue;
        const auto& q=instances_[item.slot];
        const auto& order=item.order;
        if (q.opacity<threshold || px<q.x || px>=q.x+q.width || py<q.y || py>=q.y+q.height) continue;
        if (best && std::tie(order.layer,order.depth,order.id,item.slot)<=
            std::tie(best->order.layer,best->order.depth,best->order.id,prior)) continue;
        const auto opacity=[&](Rect r) {
            if (r.x>=atlas.width || r.y>=atlas.height || r.width>atlas.width-r.x ||
                r.height>atlas.height-r.y || q.palette>=atlas.palettes.size())
                throw std::invalid_argument("invalid indexed sprite");
            const auto sx=static_cast<float>(r.width)/q.width;
            const auto sy=static_cast<float>(r.height)/q.height;
            const auto u=(px-q.x)*sx,v=(py-q.y)*sy;
            const auto sample=[&](float dx,float dy) {
                auto local=[](float c,std::uint32_t maximum) {
                    return static_cast<std::uint32_t>(std::clamp(static_cast<double>(c),0.,
                        static_cast<double>(maximum-1)));
                };
                const auto col=local(u+dx,r.width),row=local(v+dy,r.height);
                const auto color=atlas.indices[std::size_t{r.y+row}*atlas.width+r.x+col];
                if (color==clear) return 0.f;
                if (color>=16) throw std::invalid_argument("invalid color index");
                return static_cast<float>(atlas.palettes[q.palette][color]>>24)/255.f;
            };
            const auto a=.25f*sx,b=.25f*sy;
            return std::max(sx,sy)<=1.001f?sample(0,0):
                (sample(a,b)+sample(-a,-b)+sample(a,-b)+sample(-a,b))*.25f;
        };
        auto alpha=opacity(q.texels);
        if (q.mip.weight>0) {
            const auto reduced=opacity({q.mip.x,q.mip.y,(q.texels.width+1)/2,(q.texels.height+1)/2});
            alpha+=(reduced-alpha)*q.mip.weight;
        }
        alpha*=q.opacity;
        if (cutaway_ && cutaway_->covers(order)) alpha*=cutaway_->opacity(px,py);
        if (alpha<threshold) continue;
        best=Hit{item.token,order,q,alpha};
        prior=item.slot;
    }
    return best;
}
} // namespace meridian::pixels
