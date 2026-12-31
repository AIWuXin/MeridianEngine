// A consistent synthetic receipt, then corrupt one independent fact at
// a time. A false reject, a capacity overflow or a stale cutoff must not
// be masked by a matching assignment count or ordered digest.
#include "allocation_audit.hpp"
#include <string_view>

namespace {
using namespace lab;
using namespace lab::allocation;

struct Record {
    MatchInput data;
    std::vector<U32> answers;
    MatchStats totals{8000,0,4000,0};
    bool wrong_cutoff{};
    Record() {
        data.capacity.assign(4,1000);
        for (U32 i=0;i<4000;++i) {
            const auto r=i%4;
            answers.push_back(r);
            data.choices.push_back({(r+1)%4,2});
            data.choices.push_back({r,1});
            data.choices.push_back({(r+2)%4,0});
            data.choices.push_back({(r+3)%4,0});
            data.offsets.push_back((i+1)*4);
        }
    }
    const MatchInput& input() const {return data;}
    std::span<const U32> assignments() const {return answers;}
    U32 tried(U32) const {return 2;}
    U32 filled(U32) const {return 1000;}
    std::optional<Standing> cutoff(U32 r) const {
        return Standing{3996+r-(wrong_cutoff?4u:0u),1};
    }
    MatchStats stats() const {return totals;}
    bool finished() const {return true;}
};

template<class F> void reject(F check,std::string_view why) {
    try {check();}
    catch (const std::runtime_error& error) {
        if (error.what()==why) return;
        throw;
    }
    throw std::logic_error("invalid allocation receipt was accepted");
}
}
int main() try {
    Record clean;
    Executor pool(4);
    const auto serial=inspect(clean,true);
    require(inspect_parallel(clean,true,pool)==serial && inspect_extrema(clean,true,pool)==serial,
            "audit rejected a valid receipt");
    auto verify=[&](const Record& bad,const char* why) {
        reject([&]{inspect(bad,true);},why);
        reject([&]{inspect_parallel(bad,true,pool);},why);
        reject([&]{inspect_extrema(bad,true,pool);},why);
    };
    Record changed=clean;
    changed.data.choices[0].priority=0;
    verify(changed,"blocking pair");
    // Equal priorities still prefer the lower applicant id.
    changed.data.choices[0].priority=1;
    verify(changed,"blocking pair");
    changed=clean;
    changed.data.capacity[1]=999;
    verify(changed,"capacity exceeded");
    changed=clean;
    changed.wrong_cutoff=true;
    verify(changed,"wrong cutoff");
    changed=clean;
    --changed.totals.proposals;
    verify(changed,"bad final totals");
    changed=clean;
    changed.answers.back()=unmatched;
    verify(changed,"unexplored choice");
    std::cout<<"audit_methods=3 rejected=18 result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
