#pragma once

#include <meridian/meters.hpp>
#include <algorithm>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <type_traits>

namespace meridian {
// A rising row cycles to zero immediately after reaching its target.
// first is in [1,period], target = speed * period - unused, unused < speed.
struct MeterCycle {
    Tick first;
    std::uint64_t speed,unused;
};

// A value-semantic rule maps an id to optional<MeterCycle>. A missing cycle
// means a general, editable row. The rule must be immutable, deterministic
// and self-contained since frozen copies can outlive the producer.
template<std::uint32_t Period,class Rule>
class PeriodicMeters {
    static_assert(Period>0 && Period<UINT32_MAX);
    static_assert(std::is_nothrow_invocable_r_v<std::optional<MeterCycle>,const Rule&,MeterId>);
    using Id=std::uint32_t;
    struct Formula {
        Rule rule;
        Id count;
        static Meter value(MeterCycle p,Tick t) noexcept {
            const auto age=(t%Period+Period-p.first)%Period;
            return {age*p.speed,p.speed*Period-p.unused,static_cast<std::int64_t>(p.speed)};
        }
    };
    struct Entry {
        Id id;
        std::uint16_t speed,unused;
        MeterHit hit() const noexcept {
            return {id,speed,std::uint64_t{speed}*Period-unused,unused};
        }
    };
    static_assert(sizeof(Entry)==8);
    struct Schedule {
        std::shared_ptr<const Formula> formula;
        std::vector<Id> offsets;
        std::vector<Entry> ordered;
        explicit Schedule(Formula f):formula(std::make_shared<const Formula>(std::move(f))),offsets(Period+1) {}
        std::span<const Entry> due(Tick end) const {
            const auto phase=static_cast<Id>((end-1)%Period);
            return std::span{ordered}.subspan(offsets[phase],offsets[phase+1]-offsets[phase]);
        }
    };
    Meters live_;
    std::optional<Schedule> schedule_;
    std::vector<MeterHit> combined_;
    std::uint64_t rejected_{},interruptions_{};

    std::optional<MeterCycle> cycle(Id id) const {
        if (id>=size()) throw std::out_of_range("meter id");
        return schedule_?schedule_->formula->rule(id):std::nullopt;
    }
public:
    class Frozen {
        friend class PeriodicMeters;
        Meters::Frozen live_;
        std::shared_ptr<const Formula> formula_;
        Frozen(Meters::Frozen image,std::shared_ptr<const Formula> rule)
            :live_(std::move(image)),formula_(std::move(rule)) {}
    public:
        [[nodiscard]] MeterState snapshot() const {
            auto s=live_.snapshot();
            if (formula_) {
                s.rows.resize(formula_->count);
                for (Id id=0;id<formula_->count;++id)
                    if (auto c=formula_->rule(id)) s.rows[id]=Formula::value(*c,s.now);
            }
            return s;
        }
        void write(ArchiveWriter& w,Id tag) const {
            if (formula_) snapshot().write(w,tag);
            else live_.write(w,tag);
        }
    };
    [[nodiscard]] Frozen freeze() const {
        return {live_.freeze(),schedule_?schedule_->formula:nullptr};
    }
    void install(Meters source) {
        live_=std::move(source);
        schedule_.reset();
        combined_.clear();
    }
    [[nodiscard]] Tick now() const noexcept {return live_.now();}
    [[nodiscard]] Id size() const noexcept {return schedule_?schedule_->formula->count:live_.size();}
    [[nodiscard]] Id active() const noexcept {
        return live_.active()+(schedule_?static_cast<Id>(schedule_->ordered.size()):0u);
    }
    [[nodiscard]] bool recurring() const noexcept {return schedule_.has_value();}
    [[nodiscard]] std::uint64_t rejected_rules() const noexcept {return rejected_;}
    [[nodiscard]] std::uint64_t interrupted_rules() const noexcept {return interruptions_;}
    [[nodiscard]] bool fixed(Id id) const {return cycle(id).has_value();}
    [[nodiscard]] Meter at(Id id) const {
        const auto c=cycle(id);
        return c?Formula::value(*c,now()):live_.at(id);
    }
    [[nodiscard]] std::optional<Tick> due(Id id) const {
        const auto c=cycle(id);
        if (!c) return live_.due(id);
        return now()+Period-(now()%Period+Period-c->first)%Period;
    }
    void pack() {live_.repack(MeterLayout::deadline);}

    // Validate EVERY row before committing the representation change. A
    // rejected activation keeps the previous solver intact. Reapply the
    // same rule after loading a general snapshot to resume auto-repetition.
    [[nodiscard]] bool activate(Rule rule) {
        const auto reject=[&] {++rejected_;return false;};
        if (schedule_) return schedule_->formula->rule==rule || reject();
        if (now()>UINT64_MAX-Period) return reject();
        Schedule next({std::move(rule),size()});
        const auto& f=*next.formula;
        std::vector<Meter> variable;
        for (Id i=0;i<f.count;++i) {
            const auto row=live_.at(i);
            if (auto c=f.rule(i)) {
                if (!c->first || c->first>Period || !c->speed || c->speed>UINT16_MAX ||
                    c->unused>=c->speed || Formula::value(*c,now())!=row) return reject();
                ++next.offsets[c->first];
            } else {
                if (variable.size()<=i) variable.resize(std::size_t{i}+1);
                variable[i]=row;
            }
        }
        std::partial_sum(next.offsets.begin(),next.offsets.end(),next.offsets.begin());
        next.ordered.resize(next.offsets.back());
        auto cursor=next.offsets;
        for (Id i=0;i<f.count;++i) if (auto c=f.rule(i))
            next.ordered.at(cursor.at(c->first-1)++)={i,static_cast<std::uint16_t>(c->speed),
                                                       static_cast<std::uint16_t>(c->unused)};
        Meters split(variable,now());
        live_=std::move(split);
        schedule_.emplace(std::move(next));
        return true;
    }
    void deactivate() {
        if (!schedule_) return;
        const auto s=freeze().snapshot();
        install(Meters(s.rows,s.now));
    }
    // Variable rows stop on completion. Fixed rows are already reset when
    // this returns. Hits for both sets are merged by ascending logical id.
    std::span<const MeterHit> advance(Tick end) {
        if (!schedule_) return live_.advance(end);
        if (end<=now() || end-now()!=1 || end>UINT64_MAX-Period)
            throw std::out_of_range("periodic meters require one representable step");
        const auto fixed_hits=schedule_->due(end);
        const auto hits=live_.advance(end);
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
    // Streaming form of advance(). The visitor receives each hit in
    // ascending id order and whether the cycle has already been reset.
    // The clock has advanced when the first visitor runs. The visitor
    // cannot mutate this scheduler or retain references to its output.
    // An exception aborts delivery, not the already committed meter step.
    template<class Visitor> void visit_due(Tick end,Visitor&& visit) {
        if (!schedule_) {
            for (const auto& hit:live_.advance(end)) visit(hit,false);
            return;
        }
        if (end<=now() || end-now()!=1 || end>UINT64_MAX-Period)
            throw std::out_of_range("periodic meters require one representable step");
        auto fixed_hits=schedule_->due(end);
        const auto hits=live_.advance(end);
        auto it=hits.begin();
        for (const auto& row:fixed_hits) {
            while (it!=hits.end() && it->id<row.id) visit(*it++,false);
            visit(row.hit(),true);
        }
        while (it!=hits.end()) visit(*it++,false);
    }
    // Interrupting any fixed cycle materializes ALL implicit rows at this
    // boundary. The caller must then supply explicit restarts via apply().
    [[nodiscard]] bool apply(std::span<const MeterEdit> edits) {
        if (schedule_) {
            for (const auto& e:edits) {
                if (e.id>=size()) return false;
                if (!fixed(e.id)) continue;
                const auto s=freeze().snapshot();
                Meters general(s.rows,s.now);
                if (!general.apply(edits)) return false;
                install(std::move(general));
                ++interruptions_;
                return true;
            }
        }
        return live_.apply(edits);
    }
};
} // namespace meridian
