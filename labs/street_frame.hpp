#pragma once
#include "street_day.hpp"
#include <chrono>

namespace lab::city {
// One address record per resident. Stable across both bridge policies.
struct Address {
    U32 house,work;
    CellIndex home,job;
};
struct Stride {
    U32 id,waited;
    float x,y,dx,dy;
    bool queued() const noexcept {return dx==0 && dy==0;}
    Point at(double phase) const noexcept {
        const auto t=std::clamp(phase,0.,1.);
        return {x+dx*t,y+dy*t};
    }
};
struct StreetFrame {
    U32 tick{},sent{},arrived{},leg{},watch=UINT32_MAX;
    bool closed{},disruption{};
    Traffic count{};
    StreetTotals totals{};
    Outcome watched{};
    std::array<U32,4> lines{};
    std::shared_ptr<const std::vector<Address>> addresses;
    std::vector<Stride> active;
    Clock::time_point published{};
    double phase{};
    U32 speed{};
    struct Team {
        U32 id{},arrived{};
        Tick finish{},due{},forecast{},value{},goal{};
        U64 ticket{};
        bool operator==(const Team&) const=default;
    };
    Team team{};
    double interpolation(Clock::time_point now) const noexcept {
        return std::clamp(phase+std::chrono::duration<double>(now-published).count()*10.*speed,0.,1.);
    }
    const Stride* find(U32 id) const {
        const auto it=std::lower_bound(active.begin(),active.end(),id,
            [](const Stride& s,U32 key){return s.id<key;});
        return it==active.end() || it->id!=id?nullptr:&*it;
    }
    // Prefer an actual queue, then a moving traveler. Cycle in id order.
    U32 next(U32 current,bool wait=false) const noexcept {
        if (active.empty()) return UINT32_MAX;
        auto it=std::upper_bound(active.begin(),active.end(),current,
            [](U32 key,const Stride& s){return key<s.id;});
        if (it==active.end()) it=active.begin();
        if (wait && count.queued) {
            auto first=it;
            do {
                if (it->queued()) return it->id;
                if (++it==active.end()) it=active.begin();
            } while (it!=first);
        }
        return it->id;
    }
    bool at_job(U32 id) const noexcept {return (id<sent)!=(leg!=0);}
    Point where(U32 id,double progress) const {
        if (auto m=find(id)) return m->at(progress);
        auto& a=addresses->at(id);
        return location(at_job(id)?a.job:a.home);
    }
    U32 residents() const noexcept {return addresses?static_cast<U32>(addresses->size()):0;}
};
class StreetCapture {
    // All movements in this fixture take one or two ticks per grid edge.
    // Bake a compact half-cell pose for each (contracted link, elapsed tick).
    // The table is derived from immutable geometry and is never saved.
    struct Pose {
        std::int16_t x,y;
        std::int8_t dx,dy;
    };
    std::vector<Pose> poses;
    std::vector<U32> offsets;
    U64 road_key,assignment_key;
    std::shared_ptr<const std::vector<Address>> addresses;
    std::vector<const Journey*> travelers;
public:
    template<class Profile>
    explicit StreetCapture(const Profile& day):road_key(day.roads.digest),assignment_key(day.roster) {
        const auto& network=day.roads.graph();
        const auto links=network.links();
        offsets.reserve(links.size()+1);
        U64 total=0;
        for (auto& link:links) total+=link.passage.ticks;
        require(total<UINT32_MAX,"street pose table too large");
        poses.reserve(static_cast<std::size_t>(total));
        for (LinkId i=0;i<links.size();++i) {
            offsets.push_back(static_cast<U32>(poses.size()));
            for (auto step:network.trace(i)) {
                const auto n=step.end-step.begin;
                require(n==1 || n==2,"unsupported street duration");
                const auto a=location(step.from)*2.;
                const auto delta=(location(step.to)*2.-a)*(1./n);
                for (U32 t=0;t<n;++t) {
                    const auto p=a+delta*t;
                    poses.push_back({static_cast<std::int16_t>(p.x),static_cast<std::int16_t>(p.y),
                        static_cast<std::int8_t>(delta.x),static_cast<std::int8_t>(delta.y)});
                }
            }
            require(poses.size()==offsets.back()+links[i].passage.ticks,"missing street poses");
        }
        offsets.push_back(static_cast<U32>(poses.size()));
        auto people=std::make_shared<std::vector<Address>>();
        people->reserve(day.residents);
        for (U32 id=0;id<day.residents;++id) {
            const auto& h=day.door(id,false);
            const auto& j=day.door(id,true);
            people->push_back({h.plot,j.plot,h.cell,j.cell});
        }
        addresses=std::move(people);
        travelers.reserve(day.residents);
    }
    U64 pose_bytes() const noexcept {
        return offsets.capacity()*sizeof(U32)+poses.capacity()*sizeof(Pose);
    }
    void copy(const StreetDay& day,StreetFrame& out,U32 watch=UINT32_MAX) {
        require(day.residents==addresses->size() && day.roads.digest==road_key &&
            day.roster==assignment_key,"street roster changed");
        out.team={};
        out.tick=day.now();
        const auto now=out.tick?out.tick-1:0;
        out.leg=now>=StreetDay::return_at;
        out.closed=day.closed();
        out.disruption=day.disruption;
        out.totals=day.stats[out.leg];
        out.sent=out.totals.sent;
        out.arrived=out.totals.arrived;
        out.watch=watch<day.residents?watch:UINT32_MAX;
        out.watched=watch<day.residents?day.outcome(watch,out.leg):Outcome{};
        poses_for(day.roads,day.transit,out);
    }
    // A second host can drive the same street renderer with its own clock,
    // receipts, workforce and schedule. Only immutable addresses are shared.
    void copy_active(const Streets& roads,const Transit& sim,U64 roster,StreetFrame& out) {
        require(roads.digest==road_key && roster==assignment_key && sim.now()==out.tick,
            "street observation changed host");
        poses_for(roads,sim,out);
    }
private:
    void poses_for(const Streets& roads,const Transit& sim,StreetFrame& out) {
        out.addresses=addresses;
        out.count=sim.counts();
        const auto now=out.tick?out.tick-1:0;
        for (U32 i=0;i<4;++i)
            out.lines[i]=static_cast<U32>(sim.queue_size(roads.bridge[i]));
        sim.journey_refs(travelers);
        out.active.clear();
        if (out.active.capacity()<travelers.size())
            out.active.reserve(std::min(addresses->size(),travelers.size()+4096));
        const auto nodes=roads.graph().original_nodes();
        for (const auto* ref:travelers) {
            const auto& j=*ref;
            const auto id=static_cast<U32>(j.request.id);
            if (j.stage==Stage::moving) {
                const auto k=offsets[j.link]+static_cast<U32>(now-j.entered);
                require(k<offsets[j.link+1],"invalid street position");
                const auto at=poses[k];
                out.active.push_back({id,static_cast<U32>(j.waited),
                    .5f*at.x,.5f*at.y,.5f*at.dx,.5f*at.dy});
            } else {
                require(j.stage==Stage::queued,"unexpected street state");
                const auto waited=j.waited+now+1-j.ready;
                const auto p=location(nodes[j.node]);
                out.active.push_back({id,static_cast<U32>(waited),
                    static_cast<float>(p.x),static_cast<float>(p.y),0,0});
            }
        }
        require(out.active.size()==out.count.total() && out.active.size()+out.arrived==out.sent,
            "incomplete street observation");
        travelers.clear();
        out.published=Clock::now();
        out.phase=0.;
        out.speed=0;
    }
};
} // namespace lab::city
