#pragma once
#include "metrics.hpp"
#include <meridian/access_flow.hpp>
#include <meridian/time.hpp>
#include <array>
#include <compare>
#include <span>
#include <utility>
#include <vector>

// Host experiment. Both branches replay exactly the same cohort at the
// same instants, even when an edit changes access to the original doors.
namespace lab::visits {
using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;
using Field=std::vector<TravelCell>;
constexpr U32 per_door=16,window=40;
constexpr U32 quota(TravelCell c) {return c.terminal?1u:c.effort==1?3u:1u;}
struct Request { VisitId id; CellIndex source; };
struct Demand {
    std::vector<CellIndex> doors;
    std::array<std::vector<Request>,window> releases;
    explicit Demand(std::vector<CellIndex> input):doors(std::move(input)) {
        require(!doors.empty() && doors.size()<=4096,"invalid doors");
        for (U32 i=0;i<doors.size();++i) for (U32 k=0;k<per_door;++k) {
            const auto id=i*per_door+k;
            const auto phase=meridian::draw(2,i,doors[i],0)%window;
            const auto tick=(phase+U64{k}*window/per_door)%window;
            releases[tick].push_back({id,doors[i]});
        }
    }
    U32 size() const noexcept {return static_cast<U32>(doors.size())*per_door;}
};
struct Outcome {
    U32 remaining;
    U64 elapsed,wait;
    auto operator<=>(const Outcome&) const=default;
};
struct Run {
    AccessFlow flow;
    U32 completed{},peak_line{};
    U64 waiting{},walking{},final_tick{};
    std::vector<U32> served_at;
    static std::vector<U32> limits(std::span<const TravelCell> field) {
        std::vector<U32> out;
        out.reserve(field.size());
        for (auto c:field) out.push_back(quota(c));
        return out;
    }
    Run(Lattice grid,const Field& field,U32 n)
        :flow(grid,field,limits(field),n),served_at(grid.size()) {}
    bool running() const noexcept {
        return flow.now()<window || flow.next_action()!=UINT64_MAX;
    }
    Outcome outcome() const noexcept {return {flow.slots()-completed,walking+waiting,waiting};}
    void step(const Demand& demand) {
        const auto now=flow.now();
        if (now<window)
            for (auto order:demand.releases[now])
                require(flow.submit(order.id,order.source),"cannot admit visitor");
        for (auto receipt:flow.step()) {
            ++completed;
            ++served_at[receipt.terminal];
            final_tick=now;
        }
        const auto counts=flow.counts();
        peak_line=std::max(peak_line,counts.queued);
        // Integrate every interval, including time spent by visitors who
        // have not yet arrived. Otherwise a blocked well can look faster.
        waiting+=counts.queued;
        walking+=counts.moving;
    }
    void revise(std::span<const TravelCell> field) {
        const auto old=flow.field().cells();
        require(old.size()==field.size(),"mismatched visit field");
        std::vector<FlowEdit> changes;
        for (U32 i=0;i<field.size();++i)
            if (field[i]!=old[i])
                changes.push_back({{i,old[i],field[i]},quota(old[i]),quota(field[i])});
        if (!changes.empty()) require(flow.apply(changes),"visit edit failed");
    }
};
struct Trial {
    Lattice grid;
    Field initial;
    Demand demand;
    Run original,plan;
    bool paused=false;
    double fraction{};
    U32 edits{},replays{};
    U64 revised_at{};
    Trial(Lattice area,std::span<const TravelCell> costs,std::vector<CellIndex> doors)
        :grid(area),initial(costs.begin(),costs.end()),demand(std::move(doors)),
        original(grid,initial,demand.size()),plan(grid,initial,demand.size()) {
        for (auto i:demand.doors) require(i<grid.size(),"door outside test site");
    }
    U64 now() const noexcept {return plan.flow.now();}
    bool running() const noexcept {return original.running() || plan.running();}
    void step() { original.step(demand); plan.step(demand); }
    void advance(double dt) {
        if (paused || !running()) return;
        fraction+=std::clamp(dt,0.,.5)*10.;
        while (fraction>=1. && running()) { step(); fraction-=1.; }
        if (!running()) fraction=0;
    }
    // Replaying keeps the original branch, population and schedule. Only
    // the alternative starts with the latest edited geometry.
    void restart() {
        const auto cells=plan.flow.field().cells();
        original=Run(grid,initial,demand.size());
        plan=Run(grid,Field(cells.begin(),cells.end()),demand.size());
        ++replays;
        revised_at=0;
        fraction=0;
        paused=false;
    }
    void revise(std::span<const TravelCell> costs) {
        const bool finished=!running() && !plan.flow.counts().total();
        plan.revise(costs);
        revised_at=now();
        ++edits;
        if (finished) restart();
    }
    // Candidate layouts are scored on a separate cold run. They never
    // consume live commands, reservations, time or randomness.
    Outcome score(const Field& costs) const {
        Run candidate(grid,costs,demand.size());
        while (candidate.running()) candidate.step(demand);
        return candidate.outcome();
    }
};
} // namespace lab::visits
