#pragma once
#include "metrics.hpp"
#include <meridian/archive.hpp>
#include <meridian/stream.hpp>
#include <meridian/surface_layer.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <mutex>

namespace lab::marks {
using namespace meridian;
using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;

// Fixture policy, separate from ownership, routing and the street planner.
// Readers of an old immutable version may finish after a new edit. The
// stream's invalidation rejects any obsolete upload for affected tiles.
constexpr SaveInfo schema{1,0x4d4552494d41524bULL,0};
constexpr U64 limit=1'000'000;
constexpr ReadLimits limits{20*limit,1};
constexpr std::array<unsigned,4> inks{0,7,5,1};
constexpr std::array<double,4> sizes{16,32,56,96};
constexpr U32 depth=6,pitch=1u<<depth;

inline SurfaceLayer load(ArchiveReader& r) {
    require(r.info()==schema,"wrong layer archive");
    const auto size=r.expect(1).bytes;
    require(size%20==0 && size<=limits.payload,"bad layer length");
    std::vector<LayerRun> runs;
    runs.reserve(static_cast<std::size_t>(size/20));
    for (U64 i=0;i<size/20;++i) {
        auto begin=r.integer<U64>(),end=r.integer<U64>();
        auto value=r.integer<U32>();
        require(value && value<inks.size(),"bad layer value");
        runs.push_back({begin,end,value});
    }
    r.end();
    r.finish();
    return SurfaceLayer::from_runs(runs);
}
inline void write(ArchiveWriter& w,const SurfaceLayer& layer) {
    require(w.info()==schema && layer.runs()<=limit,"layer size or format");
    w.begin({1,1,20ULL*layer.runs()});
    for (auto item:layer.snapshot()) {
        require(item.value<inks.size(),"bad layer code");
        w.integer(item.begin);
        w.integer(item.end);
        w.integer(item.value);
    }
    w.end();
}
inline double angle_for(const Camera& camera,U32 size) {
    // The selected radius is specified on the view's horizontal axis at
    // its center, then converted to a geographical distance on the sphere.
    return std::min(1.5,sizes.at(size)/(camera.pixels_per_metre()*camera.radius()));
}
inline std::vector<LayerWrite> brush(Vec center,double angle,U32 value) {
    require(value<inks.size(),"bad mark");
    const auto level=static_cast<std::uint8_t>(std::clamp(std::ceil(std::log2(36./angle)),0.,28.));
    std::vector<Cell> cells;
    require(cover_cap(center,angle,level,8192,cells),"too many mark cells");
    std::vector<LayerWrite> edits;
    edits.reserve(cells.size());
    for (auto c:cells) edits.push_back({c,value});
    return edits;
}

class Board {
    struct Revision {
        SurfaceLayer layer;
        U64 id=0;
    };
    std::deque<Revision> history_{Revision{}};
    std::size_t here_{};
    U64 serial_{},saved_{};
    bool active_{};
    std::mutex lock_;
    std::optional<SurfaceLayer> visible_;
    void update(TileStream& stream,const SurfaceLayer& next,bool show) {
        auto changes=next.changes_from(active_?current():SurfaceLayer{});
        {
            std::lock_guard guard(lock_);
            if (show && next.runs()) visible_=next;
            else visible_.reset();
        }
        stream.invalidate(changes);
    }
public:
    U32 size=2,ink=1;
    bool preview=true;
    bool active() const noexcept {return active_;}
    bool dirty() const noexcept {return history_[here_].id!=saved_;}
    const SurfaceLayer& current() const noexcept {return history_[here_].layer;}
    void saved() noexcept {saved_=history_[here_].id;}
    void toggle(TileStream& stream) {
        update(stream,active_?SurfaceLayer{}:current(),!active_);
        active_=!active_;
    }
    bool place(TileStream& stream,Vec center,double angle,bool erase=false) {
        require(active_,"annotation mode is off");
        auto edits=brush(center,angle,erase?0:ink);
        auto next=current().painted(edits);
        if (next.runs()>limit) throw std::length_error("layer archive full");
        if (!next.changes_from(current()).ranges()) return false;
        update(stream,next,true);
        history_.resize(here_+1);
        history_.push_back({std::move(next),++serial_});
        if (history_.size()>65) history_.pop_front();
        here_=history_.size()-1;
        return true;
    }
    bool travel(TileStream& stream,bool redo) {
        if (!active_ || (redo?here_+1==history_.size():!here_)) return false;
        auto target=redo?here_+1:here_-1;
        update(stream,history_[target].layer,true);
        here_=target;
        return true;
    }
    void read(TileStream& stream,ArchiveReader& r) {
        require(active_,"annotation mode is off");
        auto next=load(r);
        std::deque<Revision> history;
        history.push_back({std::move(next),serial_+1});
        update(stream,history.front().layer,true);
        ++serial_;
        history_.swap(history);
        here_=0;
        saved();
    }
    void apply(Cell tile,std::span<std::uint8_t> data) {
        std::optional<SurfaceLayer> snapshot;
        {
            std::lock_guard guard(lock_);
            snapshot=visible_;
        }
        if (!snapshot) return;
        if (auto single=snapshot->uniform(tile)) {
            if (*single) std::fill(data.begin(),data.end(),static_cast<std::uint8_t>(inks.at(*single)));
            return;
        }
        require(data.size()==pitch*pitch,"invalid decoration tile");
        std::array<LayerSample,pitch*pitch> labels;
        snapshot->raster(tile,depth,labels);
        for (std::size_t i=0;i<labels.size();++i) if (labels[i].center)
            data[i]=static_cast<std::uint8_t>(inks.at(labels[i].center));
    }
};
} // namespace lab::marks
