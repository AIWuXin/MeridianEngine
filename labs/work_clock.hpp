#pragma once

#include "crossing.hpp"
#include "population.hpp"
#include "pulse.hpp"
#include <optional>

namespace lab {
// This lab has one exactly periodic, uninterrupted kind of meter. At a
// boundary t its value is speed * ((t-first) mod period). It completes
// once at every occurrence of first, unused < speed, then restarts at 0.
// The general scheduler remains the authority for every variable-rate row.
class WorkClock {
    static constexpr U32 period=Population::period, stride=Crossing::roster/4,
                         team=Crossing::requests/4;
    struct Formula {
        U32 count{},cities{},layout{};
        bool variable(U32 i) const noexcept {return i<cities*stride && i%stride<team;}
        pulse::Pulse cycle(U32 i) const {return {i,count,period,layout-1};}
        Meter at(U32 i,Tick t) const {
            const auto p=cycle(i);
            const auto age=(t%period+period-p.first)%period;
            return {age*p.speed,p.top,static_cast<std::int64_t>(p.speed)};
        }
    };
    struct Entry {
        U32 id;
        U16 speed,unused;
        MeterHit hit() const noexcept {
            return {id,speed,U64{speed}*period-unused,unused};
        }
    };
    static_assert(sizeof(Entry)==8);
    struct Schedule {
        Formula formula;
        std::vector<U32> offsets;
        std::vector<Entry> ordered;
        explicit Schedule(Formula f):formula(f),offsets(period+1),ordered(f.count-f.cities*team) {}
        std::span<const Entry> due(Tick end) const {
            const auto phase=static_cast<U32>((end-1)%period);
            return std::span{ordered}.subspan(offsets[phase],offsets[phase+1]-offsets[phase]);
        }
    };
    Meters meters_;
    std::optional<Schedule> schedule_;
    std::vector<MeterHit> combined_;
public:
    struct Frozen {
        Meters::Frozen live;
        Formula formula;
        Frozen(Meters::Frozen image):live(std::move(image)) {}
        MeterState snapshot() const {
            auto s=live.snapshot();
            if (formula.count) {
                s.rows.resize(formula.count);
                for (U32 id=0;id<formula.count;++id)
                    if (!formula.variable(id)) s.rows[id]=formula.at(id,s.now);
            }
            return s;
        }
        void write(ArchiveWriter& w,U32 tag) const {
            if (formula.count) snapshot().write(w,tag);
            else live.write(w,tag);
        }
    };
    Frozen freeze() const {
        Frozen result{meters_.freeze()};
        if (schedule_) result.formula=schedule_->formula;
        return result;
    }
    void install(Meters source) {
        meters_=std::move(source);
        schedule_.reset();
        combined_.clear();
    }
    Tick now() const noexcept {return meters_.now();}
    U32 size() const noexcept {return schedule_?schedule_->formula.count:meters_.size();}
    U32 active() const noexcept {
        return meters_.active()+(schedule_?static_cast<U32>(schedule_->ordered.size()):0u);
    }
    bool recurring() const noexcept {return schedule_.has_value();}
    bool fixed(U32 id) const noexcept {return schedule_ && !schedule_->formula.variable(id);}
    Meter at(U32 id) const {
        if (id>=size()) throw std::out_of_range("work id");
        return fixed(id)?schedule_->formula.at(id,now()):meters_.at(id);
    }
    std::optional<Tick> due(U32 id) const {
        if (id>=size()) throw std::out_of_range("work id");
        if (!fixed(id)) return meters_.due(id);
        auto phase=schedule_->formula.cycle(id).first;
        return now()+period-(now()%period+period-phase)%period;
    }
    void pack() {meters_.repack(MeterLayout::deadline);}

    // Activation is a checked representation change. Reject modified
    // schedules or interrupted cycles, leaving the old solver untouched.
    bool activate(U32 layout,U32 cities) {
        if (!cities || cities>16 || cities*stride>size() || (layout!=1 && layout!=2) ||
            now()>UINT64_MAX-period) return false;
        if (schedule_) return schedule_->formula.cities==cities && schedule_->formula.layout==layout;
        const Formula f{size(),cities,layout};
        Schedule plan(f);
        std::vector<Meter> variable(cities*stride);
        for (U32 i=0;i<f.count;++i) {
            const auto row=meters_.at(i);
            if (f.variable(i)) variable[i]=row;
            else {
                if (f.at(i,now())!=row) return false;
                ++plan.offsets[f.cycle(i).first];
            }
        }
        std::partial_sum(plan.offsets.begin(),plan.offsets.end(),plan.offsets.begin());
        auto cursor=plan.offsets;
        for (U32 i=0;i<f.count;++i) if (!f.variable(i)) {
            const auto p=f.cycle(i);
            plan.ordered[cursor[p.first-1]++]={i,static_cast<U16>(p.speed),static_cast<U16>(p.unused)};
        }
        Meters split(variable,now());
        meters_=std::move(split);
        schedule_.emplace(std::move(plan));
        return true;
    }
    void deactivate() {
        if (!schedule_) return;
        const auto s=freeze().snapshot();
        install(Meters(s.rows,s.now));
    }

    // Only the implicit rows restart automatically. Team hits retain the
    // standard stopped-until-edited contract of Meters. The lab processes
    // both streams in one ascending id order before consuming new arrivals.
    std::span<const MeterHit> advance(Tick end) {
        if (!schedule_) return meters_.advance(end);
        if (end<=now() || end-now()!=1 || end>UINT64_MAX-period)
            throw std::out_of_range("fixed job clock must advance one tick");
        const auto fixed_hits=schedule_->due(end);
        const auto hits=meters_.advance(end);
        combined_.clear();
        combined_.reserve(fixed_hits.size()+hits.size());
        auto it=hits.begin();
        for (const auto& row:fixed_hits) {
            while (it!=hits.end() && it->id<row.id) combined_.push_back(*it++);
            combined_.push_back(row.hit());
        }
        combined_.insert(combined_.end(),it,hits.end());
        return combined_;
    }

    bool apply(std::span<const MeterEdit> edits) {
        if (schedule_) {
            for (const auto& e:edits) {
                if (e.id>=size()) return false;
                if (!fixed(e.id)) continue;
                // Materialize at this precise boundary, including any hit
                // already emitted. Never run another implicit period after
                // interruption. A stale edit cannot partially deactivate.
                const auto s=freeze().snapshot();
                Meters general(s.rows,s.now);
                if (!general.apply(edits)) return false;
                install(std::move(general));
                return true;
            }
        }
        return meters_.apply(edits);
    }
};
} // namespace lab
