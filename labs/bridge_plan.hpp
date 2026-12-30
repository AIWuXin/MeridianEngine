#pragma once

#include "crossing.hpp"
#include <meridian/calendar.hpp>

namespace lab {
// The compact plan is an input, not a cache. Only the next eight days
// are materialized. A bit selects that city's daily closure. Reopening
// at midnight also starts a new rush and must never be suppressed.
struct BridgePlan {
    static constexpr unsigned window=8,legacy_days=360,max_days=96'000;
    static constexpr Tick end_tick=Tick{max_days}*Crossing::cycle;
    unsigned days{},mask{};
    bool operator==(const BridgePlan&) const=default;
    static unsigned all(unsigned count) {
        require(count && count<=16,"bad city count");
        return (1u<<count)-1;
    }
    void validate(Tick now,unsigned count) const {
        require(days>0 && days<=max_days && now<=Tick{days}*Crossing::cycle &&
                !(mask&~all(count)),"invalid bridge plan");
    }
    void day(Calendar& out,unsigned d,unsigned count) const {
        const Tick base=Tick{d}*Crossing::cycle;
        for (unsigned i=0;i<count;++i) {
            if (d && base>=out.now()) require(out.push({base,0,i,0,0}),"bad opening");
            if ((mask&(1u<<i)) && base+Crossing::close_at>=out.now())
                require(out.push({base+Crossing::close_at,0,i,0,1}),"bad closure");
        }
    }
    void reset(Calendar& out,unsigned count) const {
        validate(out.now(),count);
        Calendar next(out.now());
        const auto first=static_cast<unsigned>(out.now()/Crossing::cycle);
        for (unsigned d=first;d<std::min(days,first+window);++d) day(next,d,count);
        out=std::move(next);
    }
    void refill(Calendar& out,unsigned count) const {
        const auto now=out.now();
        if (days<=window || !now || now%Crossing::cycle) return;
        const auto d=static_cast<unsigned>(now/Crossing::cycle)+window-1;
        if (d<days) day(out,d,count);
    }
    bool matches(const Calendar& actual,unsigned count,bool legacy=false) const {
        validate(actual.now(),count);
        Calendar expected(actual.now());
        if (legacy) {
            require(days<=legacy_days,"legacy horizon exceeded");
            const auto begin=static_cast<unsigned>(actual.now()/Crossing::cycle);
            for (unsigned d=begin;d<days;++d) day(expected,d,count);
        } else reset(expected,count);
        return actual.snapshot()==expected.snapshot();
    }
};
static_assert(BridgePlan::end_tick<UINT32_MAX);
} // namespace lab
