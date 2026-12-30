#include <meridian/tiles.hpp>
#include "morton.hpp"
#include <algorithm>
#include <cmath>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace meridian::planet {
namespace {
using Key = std::uint64_t;
using Slot = std::uint32_t;
struct Resident {
    Cell cell;
    Key last{};
    bool dirty=false,refined=false,forecast=false;
    Key drawn{};
};
struct Pending { TileRequest request; Key last; bool speculative=false; };
struct Candidate {
    Slot slot;
    double error;
    double distance;
    Key key;
    bool operator<(const Candidate& b) const noexcept {
        if (error != b.error) return error < b.error;
        if (distance != b.distance) return distance > b.distance;
        return key > b.key;
    }
};
// Project the actual face square onto the three camera axes. In the
// coordinate system where the face center ray n has unit length, any ray
// in this cell before normalization is n + d. The normal component of d
// is zero and each face-tangent component is bounded by half*|n[face]|.
// This gives exact intervals for the numerators and a conservative upper
// bound for the common divisor. In particular cells near a cube corner
// need a much smaller footprint than an enclosing face-space sphere.
struct Clip {
    using Intervals=std::array<double,3>;
    Vec forward,right,up;
    Intervals z,x,y;
    double scale,x_limit,y_limit;
    static Intervals bounds(Vec axis) noexcept {
        const auto a=std::abs(axis.x),b=std::abs(axis.y),c=std::abs(axis.z);
        return {b+c,a+c,a+b};
    }
    Clip(const Camera& view,double margin) noexcept
        :forward(view.frame().center()),right(view.frame().right()),up(view.frame().up()),
         z(bounds(forward)),x(bounds(right)),y(bounds(up)),
         scale(view.radius()*view.pixels_per_metre()),
         x_limit((view.center().x+margin)/scale),
         y_limit((view.center().y+margin)/(scale*view.compression())) {}
    bool covers(Face face,Vec n,double half) const noexcept {
        constexpr double slack=1.e-13;
        const auto i=static_cast<unsigned>(face)/2;
        const auto h=half*std::abs(i==0?n.x:i==1?n.y:n.z);
        if (dot(n,forward)<-h*z[i]-slack) return false;
        // The farthest corner on this face has length at most
        // sqrt(1+2*h*(|n_u|+|n_v|+h)). Keep the simpler chord bound too.
        const auto delta=n-forward;
        const auto u=std::abs(dot(delta,right)),v=std::abs(dot(delta,up));
        const auto chord=std::sqrt(2.)*half+slack;
        if (u>x_limit+chord || v>y_limit+chord) return false;
        const auto far_length=std::sqrt(1.+2*h*(bounds(n)[i]+h));
        return u<=x_limit*far_length+h*x[i]+slack && v<=y_limit*far_length+h*y[i]+slack;
    }
};
bool overlap(Cell a, Cell b) {
    if (a.face != b.face) return false;
    if (a.level > b.level) std::swap(a,b);
    const auto shift = b.level-a.level;
    return a.x == (b.x >> shift) && a.y == (b.y >> shift);
}
}

bool cover(const Camera& camera,std::uint8_t level,double margin,Slot limit,std::vector<Cell>& out) {
    if (level>28 || !std::isfinite(margin) || margin<0)
        throw std::invalid_argument("invalid fixed coverage");
    out.clear();
    const Clip clip(camera,margin);
    auto visit=[&](auto& self,Cell c)->bool {
        if (!clip.covers(c.face,c.sample(),1./(1u<<c.level))) return true;
        if (c.level==level) {
            if (out.size()>=limit) return false;
            out.push_back(c);
            return true;
        }
        for (auto child:c.children()) if (!self(self,child)) return false;
        return true;
    };
    for (Slot i=0;i<6;++i) {
        if (!visit(visit,Cell{static_cast<Face>(i),0,0,0})) {
            out.clear();
            return false;
        }
    }
    return true;
}

struct Tiles::Impl {
    TileBudget budget;
    Key frame = 0, token = 0;
    std::vector<Resident> slots;
    std::unordered_map<Key,Slot> lookup;
    std::unordered_map<Key,Pending> pending;
    std::vector<TileRequest> issued;
    std::vector<Pending*> previous;
    std::vector<TileRef> draw;
    std::vector<Cell> missing,horizon;
    std::vector<std::pair<double,std::size_t>> priorities;
    Slot urgent_count=0;
    double previous_scale=0;
    std::priority_queue<Candidate> work;
    TileStats counters{};

    explicit Impl(TileBudget config) : budget(config) {
        if (budget.slots < 6 || !budget.max_pending || budget.max_level > 28 ||
            !(budget.error_ratio > 0 && budget.split_px > budget.merge_px &&
            budget.merge_px > 0 && budget.margin_px >= 0 && budget.blend_px>=0 &&
            budget.blend_px<=budget.split_px*.5 &&
            budget.blend_px<=budget.split_px-budget.merge_px) ||
            !std::isfinite(budget.error_ratio + budget.split_px + budget.margin_px))
            throw std::invalid_argument("invalid tile budget");
        slots.reserve(budget.slots);
        lookup.reserve(budget.slots);
        for (Slot i = 0; i < 6; ++i) {
            Cell c{static_cast<Face>(i),0,0,0};
            slots.push_back({c});
            lookup.emplace(c.key(),i);
        }
    }

    void want(Cell c) {
        const auto id = c.key();
        auto it = pending.find(id);
        if (it == pending.end()) missing.push_back(c);
        else {
            auto& job=it->second;
            if (job.speculative) ++counters.promotions;
            job.speculative=false;
            job.last=frame;
            ++urgent_count;
        }
    }
    void pin(Slot index) {
        auto& tile = slots[index];
        if (tile.forecast) {
            tile.forecast=false;
            ++counters.forecast_hits;
        }
        tile.last = frame;
        ++counters.pinned;
        if (tile.dirty) want(tile.cell);
    }
    // Keep hysteresis for residency, but choose the same two displayed
    // levels in either zoom direction. All projected errors at a given
    // level agree, so clipping to this analytic level cannot create a
    // descendant of another displayed leaf.
    void emit(Slot index,double error) {
        if (!budget.blend_px) {
            const auto& tile=slots[index];
            draw.push_back({tile.cell,index,error,tile.dirty});
            return;
        }
        const double low=budget.split_px-budget.blend_px;
        while (slots[index].cell.level && error*2<=low) {
            index=lookup.at(slots[index].cell.parent().key());
            error*=2;
        }
        auto& tile=slots[index];
        if (tile.drawn==frame) return;
        tile.drawn=frame;
        TileRef ref{tile.cell,index,error,tile.dirty};
        if (tile.cell.level && error*2<budget.split_px) {
            const auto parent=lookup.at(tile.cell.parent().key());
            const auto x=std::clamp((budget.split_px-error*2)/budget.blend_px,0.,1.);
            ref.parent_slot=parent;
            ref.parent_weight=x*x*(3.-2.*x);
            ref.stale|=slots[parent].dirty;
            ++counters.blending;
        }
        draw.push_back(ref);
    }
    void consider(Slot index,const Clip& clip,Vec n) {
        auto& tile = slots[index];
        const auto c = tile.cell;
        const double extent = 1./(1u << c.level);
        const auto delta=n-clip.forward;
        const double err = 2*extent*clip.scale*budget.error_ratio;
        // With a blend, emit() never shows children below the low end.
        // During progressive selection leave those pages in the LRU, so
        // they can be reused without crowding out visible coarser pages.
        const bool hold=tile.refined && !(budget.progressive && budget.blend_px);
        const auto threshold = hold ? budget.merge_px : budget.split_px-budget.blend_px;
        if (c.level < budget.max_level && err > threshold) {
            work.push({index,err,dot(delta,delta),c.key()});
        } else {
            tile.refined = false;
            emit(index,err);
        }
    }

    void visit(Slot index,const Clip& clip) {
        const auto c=slots[index].cell;
        const auto n=c.sample();
        if (clip.covers(c.face,n,1./(1u<<c.level))) consider(index,clip,n);
    }

    // Charge one slot for each visible quadrant, including pending or
    // deferred ones. A missing sibling may never coarsen the others.
    // At rest, warm the outer siblings of the coarse levels too: the
    // first zoom-out after a pause has no previous forecast to rely on.
    void quadrants(const Candidate& group,const Clip& clip,Slot& spare,
                   double defer_below,bool warm) {
        auto& parent=slots[group.slot];
        const bool border=warm && group.error>2*budget.split_px;
        bool waiting=false,refined=false;
        for (auto child:parent.cell.children()) {
            const auto n=child.sample();
            const bool visible=clip.covers(child.face,n,1./(1u<<child.level));
            if (!visible && !border) continue;
            --spare;
            const auto key=child.key();
            if (auto found=lookup.find(key);found!=lookup.end()) {
                pin(found->second);
                if (visible) {
                    refined=true;
                    consider(found->second,clip,n);
                }
                continue;
            }
            if (group.error>defer_below || pending.contains(key)) want(child);
            waiting=true;
            if (visible) {
                TileRef ref{child,group.slot,group.error,parent.dirty};
                ref.inherited=true;
                draw.push_back(ref);
                ++counters.inherited;
            }
        }
        parent.refined=refined;
        if (waiting) ++counters.fallbacks;
    }

    Slot select(const Camera& camera,double defer_below,bool warm) {
        const Clip clip(camera,budget.margin_px);
        Slot spare=budget.slots-6;
        for (Slot i = 0; i < 6; ++i) { pin(i); visit(i,clip); }
        while (!work.empty()) {
            auto candidate = work.top();
            work.pop();
            auto& parent = slots[candidate.slot];
            if (budget.progressive && spare>=4) {
                quadrants(candidate,clip,spare,defer_below,warm);
                continue;
            }
            bool complete = spare>=4;
            std::array<Slot,4> children{};
            if (complete) {
                spare-=4;
                unsigned i = 0;
                for (auto child : parent.cell.children()) {
                    auto it = lookup.find(child.key());
                    if (it == lookup.end()) {
                        want(child);
                        complete = false;
                    } else {
                        children[i] = it->second;
                        pin(it->second);
                    }
                    ++i;
                }
            } else ++counters.budget_limited;
            if (complete) {
                parent.refined = true;
                for (auto child : children) visit(child,clip);
            } else {
                emit(candidate.slot,candidate.error);
                ++counters.fallbacks;
            }
        }
        return spare;
    }

    // A speculative pass walks the *desired* tree without waiting for
    // resident parents. Every child in the primary walk already has its
    // own reserved slot. A bad forecast cannot dislodge one of them.
    void predict(const Camera& view,Slot& spare,std::size_t& quota,bool receding) {
        if (!spare || !quota) return;
        // Earlier views share this frame's reservations. Cells in one
        // traversal are unique, so check just the preceding prefix.
        const auto prior=missing.size();
        horizon.clear();
        for (Slot i=0;i<6;++i) horizon.push_back(slots[i].cell);
        const auto margin=budget.margin_px+std::min(view.viewport().width,view.viewport().height)*.06;
        const Clip clip(view,margin);
        const auto error=receding?budget.split_px:
            (budget.split_px-budget.blend_px)*.8+budget.merge_px*.2;
        const auto center=view.frame().center();
        std::size_t first=0;
        while (first<horizon.size()) {
            const auto end=horizon.size();
            priorities.clear();
            for (auto i=first;i<end;++i) {
                const auto c=horizon[i];
                const auto extent=1./(1u<<c.level);
                if (c.level==budget.max_level ||
                    2*extent*clip.scale*budget.error_ratio<=error) continue;
                const auto n=c.sample();
                if ((!budget.progressive || !c.level) && !clip.covers(c.face,n,extent)) continue;
                priorities.push_back({dot(n-center,n-center),i});
            }
            std::sort(priorities.begin(),priorities.end());
            for (auto [distance,i]:priorities) {
                static_cast<void>(distance);
                for (auto c:horizon[i].children()) {
                    if (budget.progressive && !clip.covers(c.face,c.sample(),1./(1u<<c.level))) continue;
                    horizon.push_back(c);
                    const auto key=c.key();
                    auto hit=lookup.find(key);
                    if (hit!=lookup.end()) {
                        auto& page=slots[hit->second];
                        if (page.last==frame) continue;
                        if (!spare) return;
                        --spare;
                        page.last=frame;
                        ++counters.pinned;
                        continue;
                    }
                    auto p=pending.find(key);
                    if (p!=pending.end() && p->second.last==frame) continue;
                    if (std::find(missing.begin(),missing.begin()+prior,c)
                            !=missing.begin()+prior) continue;
                    if (!spare || !quota) return;
                    --spare;
                    --quota;
                    if (p==pending.end()) missing.push_back(c);
                    else {
                        p->second.last=frame;
                        p->second.speculative=true;
                    }
                }
            }
            first=end;
        }
    }

    // Preserve useful work already in flight. A tile can leave the two
    // prediction poses before reaching the present view. Cancel it on
    // an actual turn away, or when the foreground needs that reservation.
    void retain(const Camera& camera,std::span<const Camera> path,Slot& spare,std::size_t& quota) {
        previous.clear();
        for (auto& [key,job]:pending) {
            static_cast<void>(key);
            if (job.last==frame || !job.speculative) continue;
            const auto c=job.request.cell.parent();
            const auto n=c.sample();
            const auto extent=1./(1u<<c.level);
            auto near=[&](const Camera& view) {
                const auto scale=view.radius()*view.pixels_per_metre();
                const auto margin=budget.margin_px+.18*std::min(view.viewport().width,view.viewport().height);
                return 2*extent*scale*budget.error_ratio>budget.merge_px && Clip(view,margin).covers(c.face,n,extent);
            };
            if (near(camera) || std::any_of(path.begin(),path.end(),near)) previous.push_back(&job);
        }
        std::sort(previous.begin(),previous.end(),[](auto a,auto b){return a->request.token<b->request.token;});
        for (auto job:previous) {
            if (!quota || !spare) break;
            job->last=frame;
            --spare;
            --quota;
        }
    }

    std::span<const TileRequest> plan(const Camera& camera, Slot issue_limit,std::span<const Camera> path) {
        ++frame;
        counters.pinned = counters.fallbacks = counters.budget_limited = counters.blending = 0;
        counters.inherited=0;
        draw.clear(); missing.clear(); issued.clear();
        urgent_count=0;
        // Zooming out doubles the area across each axis every octave.
        // Keep all resident detail and all active foreground requests. A
        // missing last level which will already be too fine at the first
        // future pose can wait one frame. Stop deferring on rest/reversal.
        const auto scale=camera.pixels_per_metre();
        const bool receding=budget.progressive && scale<previous_scale && !path.empty()
            && path.front().pixels_per_metre()<scale && path.back().pixels_per_metre()<scale;
        const auto defer_below=receding?(budget.split_px-budget.blend_px)*
            std::min(2.,scale/path.front().pixels_per_metre()):0.;
        auto spare=select(camera,defer_below,path.empty() || scale==previous_scale);
        previous_scale=scale;
        const auto primary=missing.size();
        const auto room=budget.max_pending-std::min<std::size_t>(budget.max_pending,
            primary+urgent_count);
        auto quota=budget.buffered_prefetch?room:std::min<std::size_t>(room,budget.max_pending/2);
        if (budget.buffered_prefetch && !path.empty() && spare && quota)
            retain(camera,path,spare,quota);
        for (std::size_t i=0;i<path.size() && quota && spare;++i) {
            const auto at=receding?path.size()-1-i:i;
            predict(path[at],spare,quota,receding);
        }
        counters.canceled += std::erase_if(pending,[&](const auto& pair) {
            return pair.second.last != frame;
        });
        for (auto c : missing) {
            if (issued.size() >= issue_limit || pending.size() >= budget.max_pending) break;
            TileRequest request{c,++token};
            const bool predicted=issued.size()>=primary;
            pending.emplace(c.key(),Pending{request,frame,predicted});
            if (predicted) ++counters.speculative;
            issued.push_back(request);
            ++counters.requested;
        }
        return issued;
    }

    std::optional<Slot> allocate(Cell c, const std::function<void(Slot)>& upload) {
        const auto key = c.key();
        if (auto it = lookup.find(key); it != lookup.end()) {
            if (upload) upload(it->second);
            slots[it->second].dirty = false;
            return it->second;
        }
        Slot chosen = static_cast<Slot>(slots.size());
        if (chosen < budget.slots) {
            if (upload) upload(chosen);
            slots.push_back({c,frame});
        } else {
            auto oldest = frame;
            for (Slot i = 6; i < slots.size(); ++i) {
                if (slots[i].last >= oldest) continue;
                oldest = slots[i].last;
                chosen = i;
            }
            if (chosen == slots.size()) return std::nullopt;
            if (upload) upload(chosen);
            lookup.erase(slots[chosen].cell.key());
            slots[chosen] = {c,frame};
            ++counters.evicted;
        }
        lookup.emplace(key,chosen);
        return chosen;
    }
};

Tiles::Tiles(TileBudget b) : impl_(std::make_unique<Impl>(b)) {}
Tiles::~Tiles() = default;
Tiles::Tiles(Tiles&&) noexcept = default;
Tiles& Tiles::operator=(Tiles&&) noexcept = default;
std::span<const TileRequest> Tiles::plan(const Camera& c,Slot limit,const Camera* future) {
    return plan_path(c,limit,future?std::span{future,1}:std::span<const Camera>{});
}
std::span<const TileRequest> Tiles::plan_path(const Camera& c,Slot limit,std::span<const Camera> path) {
    return impl_->plan(c,limit,path);
}
std::span<const TileRef> Tiles::visible() const noexcept { return impl_->draw; }
bool Tiles::wanted(TileRequest r) const {
    const auto& p = *impl_;
    auto it = p.pending.find(r.cell.key());
    return it != p.pending.end() && it->second.request == r;
}
bool Tiles::urgent(TileRequest r) const {
    const auto& p=*impl_;
    auto it=p.pending.find(r.cell.key());
    return it!=p.pending.end() && it->second.request==r && !it->second.speculative;
}
std::optional<Slot> Tiles::complete(TileRequest r) {
    return complete(r,{});
}
std::optional<Slot> Tiles::complete(TileRequest r,const std::function<void(Slot)>& upload) {
    auto& p = *impl_;
    if (!wanted(r)) { ++p.counters.late; return std::nullopt; }
    const bool predicted=!urgent(r);
    p.pending.erase(r.cell.key());
    auto slot = p.allocate(r.cell,upload);
    if (slot) {
        p.slots[*slot].forecast=predicted;
        ++p.counters.loaded;
    }
    return slot;
}
void Tiles::fail(TileRequest r) {
    if (wanted(r)) impl_->pending.erase(r.cell.key());
}
TileChanges::TileChanges(std::span<const Cell> regions) {
    intervals_.reserve(regions.size());
    for (auto c:regions) {
        if (!c.valid()) throw std::invalid_argument("invalid tile region");
        const auto first=detail::first_leaf(c);
        intervals_.push_back({first,first+(Key{1}<<(2*(28-c.level)))});
    }
    std::sort(intervals_.begin(),intervals_.end(),[](auto a,auto b){return a.begin<b.begin;});
    std::size_t n=0;
    for (auto current:intervals_) {
        if (n && current.begin<=intervals_[n-1].end)
            intervals_[n-1].end=std::max(intervals_[n-1].end,current.end);
        else intervals_[n++]=current;
    }
    intervals_.resize(n);
}
bool TileChanges::intersects(Cell c) const {
    if (!c.valid()) throw std::invalid_argument("invalid tile region");
    const auto first=detail::first_leaf(c);
    const auto stop=first+(Key{1}<<(2*(28-c.level)));
    auto it=std::upper_bound(intervals_.begin(),intervals_.end(),first,
        [](Key x,const Interval& range){return x<range.end;});
    return it!=intervals_.end() && it->begin<stop;
}
void Tiles::invalidate(const TileChanges& regions) {
    if (!regions.ranges()) return;
    auto& p=*impl_;
    for (auto& t:p.slots) if (regions.intersects(t.cell)) t.dirty=true;
    p.counters.canceled+=std::erase_if(p.pending,[&](const auto& pair) {
        return regions.intersects(pair.second.request.cell);
    });
}
void Tiles::invalidate(Cell region) {
    if (!region.valid()) throw std::invalid_argument("invalid tile region");
    auto& p = *impl_;
    for (auto& t : p.slots) if (overlap(t.cell,region)) t.dirty = true;
    p.counters.canceled += std::erase_if(p.pending,[&](const auto& pair) {
        return overlap(pair.second.request.cell,region);
    });
}
TileStats Tiles::stats() const noexcept {
    auto& p = *impl_;
    auto s = p.counters;
    s.resident = static_cast<Slot>(p.slots.size());
    s.pending = static_cast<Slot>(p.pending.size());
    s.draws = static_cast<Slot>(p.draw.size());
    return s;
}
} // namespace meridian::planet
