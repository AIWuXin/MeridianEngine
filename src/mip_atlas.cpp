#include <meridian/mip_atlas.hpp>
#include <algorithm>
#include <bit>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace meridian::pixels {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;

auto key(Rect r) { return std::tuple(r.y,r.x,r.height,r.width); }
U32 hash(Rect r) noexcept {
    auto v=r.x*0x85ebca6bu ^ r.y*0x9e3779b9u ^ r.width*0xc2b2ae35u ^ r.height;
    v=(v^(v>>16))*0x7feb352du;
    return v^(v>>15);
}

struct Area {
    U32 ink[16]{};
    U32 total{};
    void add(std::uint8_t index,U32 weight) noexcept {
        if (index==clear) return;
        ink[index]+=weight;
        total+=weight;
    }
    std::uint8_t representative(const Palette& colors,U32 full) const noexcept {
        if (total*2<full) return clear;
        // Quantize the coverage-weighted color to a local ink. Exact
        // integer areas handle odd sprite dimensions and atlas offsets.
        U64 r=0,g=0,b=0;
        for (U32 i=0;i<16;++i) if (ink[i]) {
            const U64 n=ink[i],rgb=colors[i];
            r+=n*(rgb&255); g+=n*((rgb>>8)&255); b+=n*((rgb>>16)&255);
        }
        auto mean=[&](U64 sum){return static_cast<int>((sum+total/2)/total);};
        int red=mean(r),green=mean(g),blue=mean(b);
        U32 score=UINT32_MAX;
        std::uint8_t chosen=0;
        for (std::uint8_t i=0;i<16;++i) if (ink[i]) {
            const U32 rgb=colors[i];
            auto dr=red-static_cast<int>(rgb&255);
            auto dg=green-static_cast<int>((rgb>>8)&255);
            auto db=blue-static_cast<int>((rgb>>16)&255);
            auto distance=static_cast<U32>(3*dr*dr+5*dg*dg+2*db*db);
            if (distance<score || (distance==score && ink[i]>ink[chosen])) {
                score=distance;
                chosen=i;
            }
        }
        return chosen;
    }
};

void reduce(AtlasView source,const Palette& colors,Rect a,Rect b,std::span<std::uint8_t> dest) {
    const auto stride=source.width;
    for (U32 y=0;y<b.height;++y) for (U32 x=0;x<b.width;++x) {
        const auto left=x*a.width,right=left+a.width;
        const auto top=y*a.height,bottom=top+a.height;
        Area area;
        for (U32 j=top/b.height;j*b.height<bottom;++j) {
            const U32 h=std::min((j+1)*b.height,bottom)-std::max(j*b.height,top);
            const U32 offset=(a.y+j)*stride+a.x;
            for (U32 i=left/b.width;i*b.width<right;++i) {
                const U32 w=std::min((i+1)*b.width,right)-std::max(i*b.width,left);
                area.add(source.indices[offset+i],w*h);
            }
        }
        dest[(b.y+y)*stride+b.x+x]=area.representative(colors,a.width*a.height);
    }
}
} // namespace

MipAtlas::MipAtlas(AtlasView src,std::span<const Rect> regions,U32 palette,U32 max_height)
    :width_(src.width),height_(src.height) {
    if (!width_ || !height_ || width_>16384 || height_>max_height || max_height>16384 ||
        src.indices.size()!=width_*height_ || palette>=src.palettes.size() ||
        !std::all_of(src.indices.begin(),src.indices.end(),[](auto c){return c<16 || c==clear;}))
        throw std::invalid_argument("invalid indexed atlas");
    std::vector<Rect> ordered(regions.begin(),regions.end());
    std::sort(ordered.begin(),ordered.end(),[](Rect a,Rect b){return key(a)<key(b);});
    const auto budget=width_*(max_height-height_);
    U32 used=0;
    for (auto r:ordered) {
        if (!r.width || !r.height || r.x>=width_ || r.y>=height_ ||
            r.width>width_-r.x || r.height>height_-r.y)
            throw std::invalid_argument("invalid sprite rectangle");
        if (!chains_.empty() && key(chains_.back().source)==key(r)) continue;
        auto start=static_cast<U32>(levels_.size());
        auto w=r.width,h=r.height;
        while (w>1 || h>1) {
            w=(w+1)/2;
            h=(h+1)/2;
            if (w*h>budget-used) throw std::length_error("mip atlas row budget exceeded");
            used+=w*h;
            levels_.push_back({0,0,w,h});
        }
        chains_.push_back({r,start,static_cast<U32>(levels_.size())});
    }
    // Descending shelves give a stable layout independent of registration
    // order and preserve every original UV and the source row pitch.
    std::vector<U32> pack(levels_.size());
    std::iota(pack.begin(),pack.end(),0u);
    std::sort(pack.begin(),pack.end(),[&](U32 i,U32 j){
        const auto& a=levels_[i];
        const auto& b=levels_[j];
        return std::tie(a.height,a.width,i)>std::tie(b.height,b.width,j);
    });
    U32 x=width_,y=height_;
    for (auto i:pack) {
        auto& r=levels_[i];
        if (r.width>width_-x) {
            x=0;
            y=height_;
            if (r.height>max_height-y) throw std::length_error("mip atlas packing exceeded height");
            height_+=r.height;
        }
        r.x=x; r.y=y;
        x+=r.width;
    }
    indices_.resize(width_*height_,clear);
    std::copy(src.indices.begin(),src.indices.end(),indices_.begin());
    for (const auto& chain:chains_)
        for (auto i=chain.begin;i<chain.end;++i)
            reduce(src,src.palettes[palette],chain.source,levels_[i],indices_);
    if (chains_.size()>=8 && chains_.size()<=65536) {
        const auto capacity=std::bit_ceil(static_cast<U32>(chains_.size())*2);
        lookup_.assign(capacity,UINT32_MAX);
        for (U32 i=0;i<chains_.size();++i) {
            auto slot=hash(chains_[i].source);
            for (U32 k=0;k<6;++k) {
                auto& value=lookup_[(slot+k)&(capacity-1)];
                if (value==UINT32_MAX) {value=i;break;}
            }
        }
    }
}

const MipAtlas::Chain* MipAtlas::find(Rect r) const noexcept {
    if (!lookup_.empty()) {
        const auto slot=hash(r);
        for (U32 k=0;k<6;++k) {
            const auto i=lookup_[(slot+k)&(lookup_.size()-1)];
            if (i==UINT32_MAX) return nullptr;
            const auto& a=chains_[i].source;
            if (a.x==r.x && a.y==r.y && a.width==r.width && a.height==r.height)
                return &chains_[i];
        }
    }
    const auto it=std::lower_bound(chains_.begin(),chains_.end(),r,
        [](const Chain& a,Rect b){return key(a.source)<key(b);});
    return it==chains_.end() || key(it->source)!=key(r)?nullptr:&*it;
}

Rect MipAtlas::select(Rect r,float w,float h) const noexcept {
    if (!(w>0 && h>0) || w*2>=static_cast<float>(r.width) ||
            h*2>=static_cast<float>(r.height)) return r;
    const auto* it=find(r);
    if (!it) return r;
    for (auto i=it->begin;i<it->end;++i) {
        const auto next=levels_[i];
        if (static_cast<float>(next.width)<w*1.25f ||
            static_cast<float>(next.height)<h*1.25f) break;
        r=next;
    }
    return r;
}

MipSample MipAtlas::sample(Rect r,float w,float h) const noexcept {
    if (!(w>0 && h>0 && r.width && r.height)) return {r};
    auto scale=std::max(w/static_cast<float>(r.width),h/static_cast<float>(r.height));
    if (scale>=.45f) return {r};
    const auto* it=find(r);
    if (!it) return {r};
    // Use the original scale for every decision. Recomputing scale from
    // rounded rectangles would overlap transitions for narrow sprites.
    for (auto i=it->begin;i<it->end && scale<.45f;++i,scale*=2) {
        const auto next=levels_[i];
        if (scale>.35f) {
            const auto t=std::clamp((.45f-scale)*10.f,0.f,1.f);
            const auto weight=std::min(1.f,t*t*(3.f-2.f*t));
            return {r,{static_cast<std::uint16_t>(next.x),static_cast<std::uint16_t>(next.y),weight}};
        }
        r=next;
    }
    return {r};
}

bool Batch::add(const Sprite& sprite,const MipAtlas& atlas,MipFilter filter) {
    if (!add(sprite)) return false;
    auto& result=instances_.back();
    if (filter==MipFilter::blend) {
        const auto choice=atlas.sample(result.texels,result.width,result.height);
        result.texels=choice.texels;
        result.mip=choice.mip;
    } else result.texels=atlas.select(result.texels,result.width,result.height);
    return true;
}
} // namespace meridian::pixels
