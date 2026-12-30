#pragma once
#include "metrics.hpp"
#include <meridian/executor.hpp>
#include <meridian/matching.hpp>
#include <array>
#include <numeric>
#include <utility>

namespace lab::allocation {
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr std::array<U32,4> quotas{500,820,1080,1200};

inline MatchInput fixture(U32 people,bool scattered,Executor& workers) {
    const U32 options=people/1000,quarter=options/4;
    MatchInput data;
    data.capacity.resize(options);
    for (U32 i=0;i<options;++i) data.capacity[i]=quotas[i%4];
    data.offsets.resize(people+1);
    data.choices.resize(people*4);
    data.offsets.back()=people*4;
    workers.run(people,4096,[&](U32,Range span) {
        for (U32 i=span.begin;i<span.end;++i) {
            data.offsets[i]=i*4;
            const auto rotation=static_cast<U32>(draw(4242,i,0,0)%4);
            for (U32 j=0;j<4;++j) {
                const auto key=draw(4242,i,j,1);
                const auto group=(rotation+j)%4;
                // One per quarter, or all four members of the home group.
                const auto r=scattered?group*quarter+static_cast<U32>(key%quarter):i/4000*4+group;
                data.choices[i*4+j]={r,static_cast<U32>((key>>40)%32)};
            }
        }
    });
    return data;
}

// A private result can be checked on the scheduled worker. Only the owner
// publishes this receipt, and only once it has received the plan at due.
struct Audit {
    U64 seats,proposals,assigned,unassigned,displacements,first,digest;
    bool operator==(const Audit&) const=default;
    void print() const {
        std::cout<<"seats="<<seats<<" proposals="<<proposals<<" assigned="<<assigned
                 <<" unmatched="<<unassigned<<" displaced="<<displacements
                 <<" first_choice="<<first<<" digest="<<digest<<'\n';
    }
};

template<class Solver> Audit inspect(const Solver& solve,bool scattered) {
    const auto& in=solve.input();
    const auto matches=solve.assignments();
    const auto m=static_cast<U32>(in.capacity.size());
    const auto n=static_cast<U32>(matches.size());
    std::vector<U32> occupancy(m);
    using Rank=std::pair<U32,U32>;
    std::vector<Rank> worst(m);
    U64 total=0,attempts=0,digest=0;
    U32 first=0;
    for (U32 i=0;i<n;++i) {
        auto tried=solve.tried(i);
        require(tried && tried<=4,"invalid proposed prefix");
        attempts+=tried;
        if (matches[i]==unmatched) {
            require(tried==4,"unexplored choice");
            continue;
        }
        auto c=in.choices[4*i+tried-1];
        require(c.resource==matches[i] && c.resource<m,"invalid assignment");
        ++total;
        ++occupancy[c.resource];
        worst[c.resource]=std::max(worst[c.resource],Rank{c.priority,i});
        digest=mix64(digest+draw(i,c.resource,tried,c.priority));
        first+=tried==1;
    }
    const auto available=std::accumulate(in.capacity.begin(),in.capacity.end(),U64{0});
    for (U32 r=0;r<m;++r) {
        require(occupancy[r]==solve.filled(r) && occupancy[r]<=in.capacity[r],"capacity exceeded");
        const auto marginal=solve.cutoff(r);
        require(bool(marginal)==(occupancy[r]==in.capacity[r]),"invalid marginal occupancy");
        if (marginal) require(worst[r]==Rank{marginal->priority,marginal->applicant},"wrong cutoff");
    }
    require(total==solve.stats().assigned && (scattered || total==available) &&
            attempts==solve.stats().proposals && solve.finished(),"bad final totals");
    // Check every preferred alternative against the independently recovered
    // weakest accepted applicant. No sampled or checksum-only validation.
    for (U32 i=0;i<n;++i) {
        for (U32 j=0;j<4;++j) {
            const auto c=in.choices[4*i+j];
            const auto r=c.resource;
            require(r<m,"invalid preferred resource");
            if (matches[i]==r) break;
            require(occupancy[r]==in.capacity[r] && worst[r]<Rank{c.priority,i},
                    "blocking pair");
        }
    }
    return {available,attempts,total,n-total,solve.stats().displacements,first,digest};
}

template<class Solver> void audit(const Solver& solve,bool scattered) {
    inspect(solve,scattered).print();
}
} // namespace lab::allocation
