#include "check.hpp"
#include <meridian/matching.hpp>
#include <algorithm>
#include <array>
#include <random>
#include <stdexcept>
#include <utility>

using namespace meridian;
using U32=std::uint32_t;
using Ids=std::vector<U32>;

void boundaries() {
    Matching empty({});
    CHECK(empty.finished() && !empty.advance() && empty.assignments().empty());
    empty.restart({});
    CHECK(empty.stats()==MatchStats{});
    THROWS_AS(std::out_of_range,empty.tried(0));
    THROWS_AS(std::out_of_range,empty.filled(0));
    THROWS_AS(std::out_of_range,empty.cutoff(0));
    THROWS_AS(std::invalid_argument,Matching({{},{},{}}));
    THROWS_AS(std::invalid_argument,Matching({{1},{1,1},{{0}}}));
    THROWS_AS(std::invalid_argument,Matching({{1},{0,3,1},{{0}}}));
    THROWS_AS(std::invalid_argument,Matching({{1},{0,1},{{0},{0}}}));
    THROWS_AS(std::invalid_argument,Matching({{1},{0,2},{{0},{0,4}}}));
    THROWS_AS(std::invalid_argument,Matching({{1},{0,1},{{1}}}));
    THROWS_AS(std::invalid_argument,Matching({{},{0,1},{{0}}}));

    MatchInput choices{{1,2,0,UINT32_MAX},{0,2,3,5,5,6},
        {{0,8},{1,2},{0,4},{2,0},{1,2},{3,UINT32_MAX}}};
    Matching m(choices);
    CHECK(!m.finished() && !m.advance(0) && m.stats().pending==4);
    CHECK(!m.last_proposal());
    CHECK(m.advance(1)==1 && m.assignments()[0]==0);
    CHECK(m.last_proposal()==Proposal{0,0,{0,8}});
    CHECK(m.advance(1)==1 && m.assignments()[0]==unmatched && m.assignments()[1]==0);
    CHECK(m.last_proposal()==Proposal{1,0,{0,4}});
    CHECK(m.cutoff(0)==Standing{1,4} && !m.cutoff(2));
    auto before=m.stats();
    THROWS_AS(std::invalid_argument,m.restart(std::array<U32,2>{1,1}));
    CHECK(m.input()==choices && m.stats()==before);
    CHECK(m.last_proposal()==Proposal{1,0,{0,4}});
    CHECK(m.advance()==4 && m.finished() && !m.advance());
    CHECK(m.last_proposal()==Proposal{2,1,{1,2}});
    CHECK(m.stats()==MatchStats{6,1,4,0});
    CHECK(m.tried(0)==2 && m.tried(3)==0 && m.tried(2)==2);
    CHECK(m.cutoff(1)==Standing{2,2} && !m.cutoff(3));
    CHECK(std::ranges::equal(m.assignments(),Ids{1,0,1,unmatched,3}));
    CHECK(m.storage_bytes()<4096);
    m.restart(std::array<U32,4>{0,0,0,0});
    CHECK(!m.last_proposal());
    CHECK(m.advance()==6 && m.finished() && !m.stats().assigned);
    CHECK(std::ranges::all_of(m.assignments(),[](auto i){return i==unmatched;}));
    m.restart(std::array<U32,4>{UINT32_MAX,UINT32_MAX,1,0});
    auto moved=std::move(m);
    CHECK(moved.advance()==4 && moved.stats()==MatchStats{4,0,3,0});
    CHECK(moved.filled(0)==2 && !moved.cutoff(0));
    CHECK(moved.cutoff(2)==Standing{2,0});
}

// An independent exhaustive oracle. For a stable assignment every preferred
// alternative is full with better-ranked incumbents. Compare each applicant
// separately against *every* stable feasible assignment, including vacancies.
struct Tiny {
    static constexpr U32 people=3,places=2,none=2;
    using Allocation=std::array<U32,people>;
    std::array<std::array<U32,places+1>,people> preference{};
    std::array<std::array<U32,people>,places> rank{};
    std::array<U32,places> limits{};
    void inspect(const MatchInput& in) {
        for (U32 r=0;r<places;++r) limits[r]=in.capacity[r];
        for (U32 i=0;i<people;++i) {
            preference[i]={3,3,2};
            for (U32 j=in.offsets[i];j<in.offsets[i+1];++j) {
                const auto c=in.choices[j];
                preference[i][c.resource]=j-in.offsets[i];
                rank[c.resource][i]=c.priority*people+i;
            }
        }
    }
    bool stable(Allocation a) const {
        for (U32 i=0;i<people;++i) if (preference[i][a[i]]>2) return false;
        for (U32 r=0;r<places;++r) {
            U32 count=0,worst=0;
            for (U32 i=0;i<people;++i) if (a[i]==r) {
                ++count;
                worst=std::max(worst,rank[r][i]);
            }
            if (count>limits[r]) return false;
            for (U32 i=0;i<people;++i) if (preference[i][r]<preference[i][a[i]] &&
                (count<limits[r] || (count && rank[r][i]<worst))) return false;
        }
        return true;
    }
    void verify(const Matching& m) {
        inspect(m.input());
        Allocation actual{};
        for (U32 i=0;i<people;++i) actual[i]=std::min(m.assignments()[i],none);
        CHECK(stable(actual));
        for (U32 code=0;code<27;++code) {
            Allocation a{code%3,code/3%3,code/9};
            if (stable(a)) for (U32 i=0;i<people;++i)
                CHECK(preference[i][actual[i]]<=preference[i][a[i]]);
        }
    }
};

void exhaustive() {
    const std::array<Ids,5> lists{{{},{0},{1},{0,1},{1,0}}};
    Tiny oracle;
    for (U32 rows=0;rows<125;++rows) for (U32 policy=0;policy<8;++policy) {
        MatchInput data;
        data.capacity={0,0};
        U32 bits=rows;
        for (U32 i=0;i<3;++i) {
            for (U32 r:lists[bits%5]) {
                const auto priority=(policy&4)?(i+(policy&3)+r)%3:((policy>>r)&1)?2-i:0u;
                data.choices.push_back({r,priority});
            }
            data.offsets.push_back(static_cast<U32>(data.choices.size()));
            bits/=5;
        }
        Matching m(std::move(data));
        for (U32 a=0;a<4;++a) for (U32 b=0;b<4;++b) {
            m.restart(std::array{a,b});
            m.advance();
            oracle.verify(m);
        }
    }
}

// Reference implementation scans incumbents and visits applicants in
// reverse id order. Neither the heap nor the production worklist is reused.
Ids reference(const MatchInput& in) {
    auto next=in.offsets;
    Ids out(next.size()-1,unmatched),priority(out.size());
    std::vector<Ids> held(in.capacity.size());
    bool changed=true;
    while (changed) {
        changed=false;
        for (U32 n=static_cast<U32>(out.size());n;) {
            const auto i=--n;
            if (out[i]!=unmatched || next[i]==in.offsets[i+1]) continue;
            changed=true;
            const auto c=in.choices[next[i]++];
            priority[i]=c.priority;
            auto& pool=held[c.resource];
            pool.push_back(i);
            out[i]=c.resource;
            if (pool.size()>in.capacity[c.resource]) {
                auto worst=std::max_element(pool.begin(),pool.end(),[&](U32 x,U32 y){
                    return std::pair{priority[x],x}<std::pair{priority[y],y};
                });
                out[*worst]=unmatched;
                pool.erase(worst);
            }
        }
    }
    return out;
}

void randomized() {
    std::mt19937 gen(731);
    auto draw=[&](U32 n){return static_cast<U32>(gen()%n);};
    for (U32 trial=0;trial<120;++trial) {
        const U32 n=20+draw(400),k=2+draw(20);
        MatchInput in;
        Ids order;
        for (U32 r=0;r<k;++r) {
            in.capacity.push_back(draw(n/k*2+1));
            order.push_back(r);
        }
        for (U32 i=0;i<n;++i) {
            std::shuffle(order.begin(),order.end(),gen);
            const auto count=draw(k+1);
            for (U32 j=0;j<count;++j) in.choices.push_back({order[j],draw(9)});
            in.offsets.push_back(static_cast<U32>(in.choices.size()));
        }
        auto want=reference(in);
        Matching sliced(in);
        while (!sliced.finished()) {
            auto limit=1+draw(89);
            const auto used=sliced.advance(limit);
            CHECK(used && used<=limit);
            if (draw(7)==0) {
                Matching resumed(in);
                CHECK(resumed.advance(sliced.stats().proposals)==sliced.stats().proposals);
                CHECK(resumed.stats()==sliced.stats());
                CHECK(resumed.last_proposal()==sliced.last_proposal());
                CHECK(std::ranges::equal(resumed.assignments(),sliced.assignments()));
                sliced=std::move(resumed);
            }
        }
        CHECK(std::ranges::equal(want,sliced.assignments()));
        CHECK(sliced.stats().proposals<=in.choices.size());
        U32 total=0;
        for (U32 r=0;r<k;++r) {
            auto count=sliced.filled(r);
            CHECK(count<=in.capacity[r]);
            CHECK(count==static_cast<U32>(std::count(want.begin(),want.end(),r)));
            auto cut=sliced.cutoff(r);
            CHECK(bool(cut)==(count>0 && count==in.capacity[r]));
            if (cut) CHECK(want[cut->applicant]==r);
            total+=count;
        }
        CHECK(total==sliced.stats().assigned);
    }
}
// Force a million allocated heap slots, sparse rows and both prefetch paths.
// Later ids win the first resource, every rejection then visits a closed
// site and a practically unbounded fallback. Long unused tails provide the
// remaining nominal demand without amplifying the number of proposals.
void wide() {
    constexpr U32 n=128'000,quota=317;
    MatchInput in;
    in.capacity.assign(12,UINT32_MAX);
    in.capacity[0]=quota;
    in.capacity[1]=0;
    in.choices.reserve(n*12);
    in.offsets.reserve(n+1);
    for (U32 i=0;i<n;++i) {
        if (i%11) for (U32 r=0;r<12;++r)
            in.choices.push_back({r,r?UINT32_MAX:n-i});
        in.offsets.push_back(static_cast<U32>(in.choices.size()));
    }
    Matching m(std::move(in));
    const auto active=n-(n+10)/11;
    CHECK(m.stats().pending==active);
    std::array<U32,8> limits{1,127,31,32,33,65535,7,397};
    std::size_t turn=0;
    while (!m.finished()) {
        auto budget=limits[turn++%limits.size()];
        auto before=m.stats();
        CHECK(!m.advance(0) && m.stats()==before);
        const auto attempts=m.advance(budget);
        CHECK(attempts && attempts<=budget);
    }
    const auto final=m.stats();
    CHECK(final.assigned==active && final.proposals==3*active-2*quota);
    CHECK(final.displacements==active-quota);
    U32 valid=0;
    for (U32 i=n;i;) {
        --i;
        if (i%11==0) {
            CHECK(!m.tried(i) && m.assignments()[i]==unmatched);
            continue;
        }
        ++valid;
        CHECK(m.tried(i)==(valid<=quota?1u:3u));
        CHECK(m.assignments()[i]==(valid<=quota?0u:2u));
        if (valid==quota) CHECK(m.cutoff(0)==Standing{i,n-i});
    }
    CHECK(valid==active && m.filled(2)==active-quota && !m.cutoff(2));
    m.restart(m.input().capacity);
    CHECK(m.advance()==final.proposals && m.stats()==final);
}
int main() { boundaries(); exhaustive(); randomized(); wide(); }
