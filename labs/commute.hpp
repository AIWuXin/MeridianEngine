#pragma once
#include "shipments.hpp"
#include <meridian/executor.hpp>
#include <meridian/matching.hpp>
#include <numeric>
#include <meridian/scheduled.hpp>
#include <memory>
#include <tuple>

// A feedback workload separate from the fixed commuting baseline. Every
// score, deadline and choice of capacity belongs to this executable.
namespace lab::commute {
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U32 applicants=Crossing::requests,destinations=static_cast<U32>(Crossing::sinks.size());
constexpr std::array<U32,destinations> quotas{3900,4700,5400,7600,6300,5500,4600,3900};
using Costs=std::array<U32,destinations>;
using CostRows=std::vector<Costs>;
inline NodeId destination(U32 r) { return Crossing::at(58,Crossing::sinks[r]); }

inline CostRows distances() {
    // Known free-flow travel at the planning boundary. Future closures and
    // actual arrival times are deliberately hidden from preference scoring.
    Routes routes(Crossing::nodes,Crossing::layout());
    CostRows result(Crossing::nodes);
    for (U32 r=0;r<destinations;++r) for (U32 node=0;node<Crossing::nodes;++node) {
        auto path=routes.next(node,destination(r));
        require(path.reachable() && path.cost<1000,"missing free-flow cost");
        result[node][r]=static_cast<U32>(path.cost);
    }
    return result;
}

inline MatchInput rank(Executor& pool,const Crossing& city,const CostRows& cost,const CostRows& memory) {
    MatchInput input;
    input.capacity.assign(quotas.begin(),quotas.end());
    input.offsets.resize(applicants+1);
    input.choices.resize(applicants*destinations);
    input.offsets[applicants]=applicants*destinations;
    pool.run(applicants,512,[&](U32,Range block) {
        for (U32 i=block.begin;i<block.end;++i) {
            auto home=city.local[i].home;
            std::array<std::pair<U32,U32>,destinations> values;
            for (U32 r=0;r<destinations;++r) {
                // Stable personal cost plus a lagged, decaying observation
                // from visits to this same destination. Lower is better.
                auto taste=static_cast<U32>(draw(7644,i,r,1)%14);
                values[r]={cost[home][r]+taste+memory[i][r],r};
            }
            std::sort(values.begin(),values.end());
            input.offsets[i]=i*destinations;
            for (U32 j=0;j<destinations;++j) {
                auto r=values[j].second;
                input.choices[i*destinations+j]={r,static_cast<U32>(draw(847,i,r,3)%128)};
            }
        }
    });
    return input;
}

inline void remember(Costs& past,U32 chosen,Tick elapsed,U32 free_flow) {
    for (auto& value:past) value=value*3/4;
    require(elapsed>=free_flow && elapsed<2000,"invalid arrival memory");
    past[chosen]+=static_cast<U32>(elapsed-free_flow+2)/4;
}

// All data below the algorithm boundary belongs to the single-city lab.
// The next morning's decisions use actual observations from the current
// day. Only the worker that owns the new city may mutate it before rollover.
struct Summary {
    U64 round{},previous_late{};
    U32 changed{},first_choices{};
    U32 previous=unmatched,current=unmatched,duration{},preference{};
};
struct Outcome {
    U32 place=unmatched,duration{};
};
struct Prepared {
    std::unique_ptr<Crossing> city;
    std::unique_ptr<Shipments> freight;
    CostRows memory;
    std::vector<Outcome> previous;
    std::vector<U32> target,tried;
    Summary info;
};

inline Prepared prepare(const CostRows& free_flow,CostRows memory,
                        std::vector<Outcome> prior,U64 round,U64 late,WorkPermit* permit) {
    Prepared next;
    auto& info=next.info;
    info.round=round;
    info.previous_late=late;
    next.city=std::make_unique<Crossing>(42);
    next.freight=std::make_unique<Shipments>();
    next.memory=std::move(memory);
    next.previous=std::move(prior);
    if (!next.previous.empty()) {
        for (U32 i=0;i<applicants;++i) {
            const auto trip=next.previous[i];
            const auto home=next.city->local[i].home;
            remember(next.memory[i],trip.place,trip.duration,free_flow[home][trip.place]);
        }
    }
    Executor serial(1);
    Matching solve(rank(serial,*next.city,free_flow,next.memory));
    while (!solve.finished()) {
        if (permit && !permit->acquire()) return {};
        solve.advance(4096);
    }
    require(solve.stats().assigned==applicants,"incomplete next shift");
    next.target.assign(solve.assignments().begin(),solve.assignments().end());
    next.tried.resize(applicants);
    for (U32 i=0;i<applicants;++i) {
        const auto selected=next.target[i];
        next.tried[i]=solve.tried(i);
        info.first_choices+=next.tried[i]==1;
        info.changed+=!next.previous.empty() && next.previous[i].place!=selected;
        next.city->local[i].target=destination(selected);
    }
    return next;
}

class Rotation {
    using Task=ScheduledTask<Prepared>;
    std::shared_ptr<const CostRows> costs_=std::make_shared<const CostRows>(distances());
    Prepared today_;
    std::unique_ptr<Task> upcoming_;
public:
    explicit Rotation(std::unique_ptr<Crossing>& city,std::unique_ptr<Shipments>& book)
        :today_(prepare(*costs_,CostRows(applicants),{},1,0,nullptr)) {
        city=std::move(today_.city);
        book=std::move(today_.freight);
    }
    bool closure(bool enabled) const noexcept { return enabled && today_.info.round%3!=0; }
    Summary describe(U32 watched) const {
        auto summary=today_.info;
        summary.current=today_.target.at(watched);
        summary.preference=today_.tried.at(watched);
        if (!today_.previous.empty()) {
            summary.previous=today_.previous[watched].place;
            summary.duration=today_.previous[watched].duration;
        }
        return summary;
    }
    void advance(const Crossing& city,const Shipments& book) {
        if (city.delivered!=applicants) return;
        const auto now=city.transport.now();
        if (!upcoming_) {
            std::vector<Outcome> prior(applicants);
            for (U32 i=0;i<applicants;++i) {
                const auto& t=city.local[i];
                require(t.finish>=t.start && t.finish<now,"missing trip observation");
                prior[i]={today_.target[i],static_cast<U32>(t.finish-t.start)};
            }
            upcoming_=std::make_unique<Task>(now-1,std::max<Tick>(600,now),
                [base=costs_,memory=std::move(today_.memory),last=std::move(prior),
                 round=today_.info.round+1,late=book.late_count](WorkPermit& permit) mutable {
                    return prepare(*base,std::move(memory),std::move(last),round,late,&permit);
                });
        }
        if (now<upcoming_->due())
            require(!upcoming_->advance(now),"early assignment");
    }
    void roll(std::unique_ptr<Crossing>& city,std::unique_ptr<Shipments>& book) {
        require(upcoming_ && city->transport.now()==upcoming_->due(),"missing assignment boundary");
        auto answer=upcoming_->advance(upcoming_->due());
        require(answer && answer->city && answer->freight,"missing next shift");
        upcoming_.reset();
        today_=std::move(*answer);
        city=std::move(today_.city);
        book=std::move(today_.freight);
    }
};
} // namespace lab::commute
