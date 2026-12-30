#include "check.hpp"
#include "../labs/allocation_audit.hpp"
#include <meridian/scheduled.hpp>

namespace {
using namespace lab::allocation;

// Expose an inconsistent result without modifying the reference solver.
// A locally consistent seat count alone must not pass the second scan.
struct View {
    const Matching& source;
    MatchInput choices;
    bool wrong_cutoff=false;
    const MatchInput& input() const {return choices;}
    auto assignments() const {return source.assignments();}
    auto tried(U32 i) const {return source.tried(i);}
    auto filled(U32 r) const {return source.filled(r);}
    auto stats() const {return source.stats();}
    bool finished() const {return source.finished();}
    auto cutoff(U32 r) const {
        auto bound=source.cutoff(r);
        if (bound && wrong_cutoff) ++bound->priority;
        return bound;
    }
};
void check_daily_audit() {
    Executor workers(4);
    constexpr U32 rows=20'000;
    Matching reference(fixture(rows,true,workers));
    CHECK(reference.advance(31)==31);
    THROWS_AS(std::runtime_error,inspect_parallel(reference,true,workers));
    while (!reference.finished()) reference.advance(1025);
    const auto expected=inspect(reference,true);
    for (U32 n:{1u,2u,4u,7u}) {
        Executor verifier(n);
        CHECK(inspect_parallel(reference,true,verifier)==expected);
    }
    View input{reference,reference.input()};
    CHECK(inspect_parallel(input,true,workers)==expected);
    input.wrong_cutoff=true;
    THROWS_AS(std::runtime_error,inspect_parallel(input,true,workers));
    input.wrong_cutoff=false;

    U32 id=0;
    while (id<rows && reference.assignments()[id]!=unmatched) ++id;
    CHECK(id<rows);
    auto& first=input.choices.choices[4*id];
    const auto original=first;
    CHECK(reference.cutoff(first.resource) && reference.cutoff(first.resource)->priority>0);
    first.priority=0; // this unassigned resident would outrank a winner
    THROWS_AS(std::runtime_error,inspect(input,true));
    THROWS_AS(std::runtime_error,inspect_parallel(input,true,workers));
    first.resource=UINT32_MAX;
    THROWS_AS(std::runtime_error,inspect(input,true));
    THROWS_AS(std::runtime_error,inspect_parallel(input,true,workers));
    first=original;

    // Neither an early success nor an early exception may leak into today.
    for (const bool corrupt:{false,true}) {
        input.wrong_cutoff=corrupt;
        ScheduledTask<Audit> pending(6000,12000,[&](WorkPermit&) {
            return inspect_parallel(input,true,workers);
        });
        CHECK(!pending.advance(11999));
        if (corrupt) THROWS_AS(std::runtime_error,pending.advance(12000));
        else CHECK(pending.advance(12000)==expected);
        CHECK(!pending.pending());
    }
    std::cout<<"lanes=1,2,4,7 rows="<<rows<<" guarded_publication=1 audit_equal=1 result=PASS\n";
}
} // namespace
int main() { check_daily_audit(); }
