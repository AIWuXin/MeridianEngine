#pragma once
#include "allocation.hpp"

namespace lab::allocation {
// The preference and result tables are immutable here. The ordered digest
// is a recurrence: give it one entire lane, never combine partial hashes.
// Other lanes reconstruct the count and lowest winning rank of every pool.
// No incumbent or preferred alternative is skipped.
template<class Solver> Audit inspect_parallel(const Solver& solve,bool scattered,Executor& pool) {
    if (pool.lanes()==1) return inspect(solve,scattered);
    require(pool.lanes()<=16 && solve.finished(),"invalid daily audit");
    const auto& in=solve.input();
    const auto result=solve.assignments();
    const U32 n=static_cast<U32>(result.size()),m=static_cast<U32>(in.capacity.size());
    require(n && n<=30'000'000 && m==n/1000,"unsupported daily allocation");
    using Rank=std::pair<U32,U32>;
    struct Count {
        U32 filled{};
        Rank worst{};
    };
    struct Slice {
        U64 attempts{},accepted{},first{};
        std::vector<Count> places;
    };
    const auto parts=pool.lanes()-1;
    std::vector<Slice> blocks(parts);
    U64 digest=0;
    pool.run(parts+1,1,[&](U32 index,Range) {
        if (!index) {
            U64 state=0;
            for (U32 i=0;i<n;++i) {
                const auto r=result[i];
                if (r==unmatched) continue;
                const auto tried=solve.tried(i);
                require(tried && tried<=4,"invalid digest prefix");
                const auto c=in.choices[i*4+tried-1];
                state=mix64(state+draw(i,r,tried,c.priority));
            }
            digest=state;
            return;
        }
        auto& local=blocks[index-1];
        local.places.resize(m);
        const auto begin=static_cast<U32>(U64{n}*(index-1)/parts);
        const auto end=static_cast<U32>(U64{n}*index/parts);
        U64 attempts=0,accepted=0,first=0;
        for (U32 i=begin;i<end;++i) {
            const auto tried=solve.tried(i);
            require(tried && tried<=4,"invalid proposed prefix");
            attempts+=tried;
            const auto r=result[i];
            if (r==unmatched) {
                require(tried==4,"unexplored choice");
                continue;
            }
            const auto c=in.choices[4*i+tried-1];
            require(c.resource==r && r<m,"invalid assignment");
            auto& bucket=local.places[r];
            ++bucket.filled;
            bucket.worst=std::max(bucket.worst,Rank{c.priority,i});
            ++accepted;
            first+=tried==1;
        }
        local.attempts=attempts;
        local.accepted=accepted;
        local.first=first;
    });

    std::vector<Count> places(m);
    U64 proposals=0,total=0,first=0,available=0;
    for (const auto& block:blocks) {
        proposals+=block.attempts;
        total+=block.accepted;
        first+=block.first;
        for (U32 r=0;r<m;++r) {
            places[r].filled+=block.places[r].filled;
            places[r].worst=std::max(places[r].worst,block.places[r].worst);
        }
    }
    for (U32 r=0;r<m;++r) {
        const auto& p=places[r];
        const auto quota=in.capacity[r];
        available+=quota;
        require(p.filled==solve.filled(r) && p.filled<=quota,"capacity exceeded");
        const auto cutoff=solve.cutoff(r);
        require(bool(cutoff)==(p.filled==quota),"invalid marginal occupancy");
        if (cutoff) require(p.worst==Rank{cutoff->priority,cutoff->applicant},"wrong cutoff");
    }
    require(total==solve.stats().assigned && (scattered || total==available) &&
            proposals==solve.stats().proposals,"bad final totals");

    // Use only the independently recovered table, never trust the solver's
    // own cutoff when checking for a blocking pair. Uneven tails are valid.
    pool.run(n,8192,[&](U32,Range rows) {
        for (U32 i=rows.begin;i<rows.end;++i) {
            const auto r=result[i];
            for (U32 j=0;j<4;++j) {
                const auto c=in.choices[4*i+j];
                require(c.resource<m,"invalid preferred resource");
                if (r==c.resource) break;
                require(places[c.resource].filled==in.capacity[c.resource] &&
                        places[c.resource].worst<Rank{c.priority,i},"blocking pair");
            }
        }
    });
    return {available,proposals,total,n-total,solve.stats().displacements,first,digest};
}

// The best rejected rank is above the worst winner iff *every* rejection
// passes the original blocking-pair test. Recover both extrema directly
// from all preferences. No cutoff or winner count supplied by the solver
// is used to decide whether an alternative is viable.
template<class Solver> Audit inspect_extrema(const Solver& solve,bool scattered,Executor& pool) {
    if (pool.lanes()==1) return inspect(solve,scattered);
    require(pool.lanes()<=16 && solve.finished(),"invalid extrema audit");
    const auto& in=solve.input();
    const auto result=solve.assignments();
    const U32 n=static_cast<U32>(result.size()),m=static_cast<U32>(in.capacity.size());
    require(n && n<=30'000'000 && m==n/1000,"invalid allocation shape");
    // Lexicographic order for the verified five-bit priorities of this lab.
    const auto rank=[](U32 priority,U32 i) {
        require(priority<32 && i<(1u<<25),"unrepresentable allocation rank");
        return (priority<<25)|i;
    };
    struct Count {
        U32 filled{},worst{},rejected=UINT32_MAX;
        void combine(const Count& other) noexcept {
            filled+=other.filled;
            worst=std::max(worst,other.worst);
            rejected=std::min(rejected,other.rejected);
        }
    };
    struct Slice {
        U64 attempts{},accepted{},first{};
        std::vector<Count> places;
    };
    const auto parts=pool.lanes()-1;
    std::vector<Slice> blocks(parts);
    U64 digest=0;
    pool.run(parts+1,1,[&](U32 k,Range) {
        if (!k) {
            // Keep the ordered recurrence and all of its original keys.
            U64 state=0;
            for (U32 i=0;i<n;++i) {
                const auto r=result[i];
                if (r==unmatched) continue;
                const auto tried=solve.tried(i);
                require(tried && tried<=4,"invalid digest prefix");
                const auto c=in.choices[i*4+tried-1];
                state=mix64(state+draw(i,r,tried,c.priority));
            }
            digest=state;
            return;
        }
        auto& local=blocks[k-1];
        local.places.resize(m);
        const auto begin=static_cast<U32>(U64{n}*(k-1)/parts);
        const auto end=static_cast<U32>(U64{n}*k/parts);
        U64 attempts=0,accepted=0,first=0;
        for (U32 i=begin;i<end;++i) {
            const auto tried=solve.tried(i);
            require(tried && tried<=4,"invalid proposal prefix");
            const auto r=result[i];
            const auto held=r!=unmatched;
            require(held || tried==4,"unexplored choice");
            attempts+=tried;
            const auto rejected=tried-static_cast<U32>(held);
            for (U32 j=0;j<rejected;++j) {
                const auto c=in.choices[i*4+j];
                require(c.resource<m && c.resource!=r,"invalid rejected prefix");
                auto& best=local.places[c.resource].rejected;
                best=std::min(best,rank(c.priority,i));
            }
            if (held) {
                const auto c=in.choices[i*4+rejected];
                require(c.resource==r && r<m,"invalid assigned resource");
                auto& winners=local.places[r];
                ++winners.filled;
                winners.worst=std::max(winners.worst,rank(c.priority,i));
                ++accepted;
                first+=tried==1;
            }
        }
        local.attempts=attempts;
        local.accepted=accepted;
        local.first=first;
    });
    std::vector<Count> places(m);
    U64 proposals=0,total=0,first=0,available=0;
    for (const auto& block:blocks) {
        proposals+=block.attempts;
        total+=block.accepted;
        first+=block.first;
        for (U32 r=0;r<m;++r) places[r].combine(block.places[r]);
    }
    for (U32 r=0;r<m;++r) {
        const auto& p=places[r];
        const auto quota=in.capacity[r];
        available+=quota;
        require(p.filled==solve.filled(r) && p.filled<=quota,"capacity exceeded");
        const auto cutoff=solve.cutoff(r);
        require(bool(cutoff)==(p.filled==quota),"invalid marginal occupancy");
        if (cutoff) require(p.worst==rank(cutoff->priority,cutoff->applicant),"wrong cutoff");
        if (p.rejected!=UINT32_MAX) require(p.filled==quota && p.worst<p.rejected,"blocking pair");
    }
    require(total==solve.stats().assigned && (scattered || total==available) &&
            proposals==solve.stats().proposals,"bad final totals");
    return {available,proposals,total,n-total,solve.stats().displacements,first,digest};
}
} // namespace lab::allocation
