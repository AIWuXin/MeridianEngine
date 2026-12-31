#include "check.hpp"
#include <meridian/codec.hpp>
#include <meridian/accrual.hpp>
#include <algorithm>
#include <array>
#include <sstream>
#include <random>
#include <thread>
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;

void ownership() {
    Membership m({4,{{1,0,1},{1,0,2},{3,1,5},{1,2,1},{}}});
    CHECK(m.size()==4 && m.extent()==5 && m.units()==9 && m.audit());
    const auto state=m.snapshot();
    const Move trip{{1,1},0,3};
    CHECK(!m.apply(std::array{trip,trip}));
    CHECK(!m.apply(std::array{trip,Move{{4,1},no_group,2}}));
    CHECK(!m.apply(std::array{trip,Move{{2,1},1,0}}));
    CHECK(!m.apply(std::array{trip,Move{{3,1},0,1}}));
    CHECK(m.snapshot()==state);
    CHECK(m.apply(std::array{trip,Move{{3,1},2,1},Move{{2,3},1,2}}));
    CHECK(m.group(1).units==1 && m.group(2).units==5 && m.group(3).units==2);
    CHECK(m.audit() && m.owner({1,1})==3 && m.owner({1,3})==no_group);
    CHECK(m.apply(std::array{Move{{1,1},3,1},Move{{2,3},2,no_group},Move{{4,1},no_group,0,4}}));
    CHECK(m.size()==4 && m.units()==8 && m.audit());
    CHECK(!m.apply(std::array{Move{{2,3},no_group,2,1}}));
    CHECK(m.apply(std::array{Move{{2,5},no_group,2,1}}));
    CHECK(m.owner({2,3})==no_group && m.owner({2,5})==2 && m.units()==9);
    CHECK(m.apply(std::array{Move{{2,5},2,2,UINT32_MAX}}));
    CHECK(m.group(2).units==UINT32_MAX && m.units()==U64{UINT32_MAX}+8 && m.audit());
    THROWS_AS(std::invalid_argument,m.grow(4));
    m.grow(12);
    CHECK(m.at(11)==Assignment{} && m.audit());
    auto bad=m.snapshot();
    bad.slots[0].generation=2;
    CHECK(!m.restore(bad) && m.audit());
    THROWS_AS(std::invalid_argument,Membership({1,{{1,1,4}}}));
}
void schedule() {
    Cadence c(4,4);
    CHECK(c.now()==0 && c.next()==1);
    THROWS_AS(std::invalid_argument,c.close(2));
    CHECK(c.close(1).front()==Window{0,0,1,4});
    auto previous=c.snapshot();
    THROWS_AS(std::invalid_argument,c.close(2,std::array{Boundary{0},Boundary{0,1,0}}));
    THROWS_AS(std::invalid_argument,c.close(2,std::array{Boundary{4}}));
    THROWS_AS(std::invalid_argument,c.close(2,std::array{Boundary{0,3,3}}));
    CHECK(c.snapshot()==previous);
    auto closed=c.close(2,std::array{Boundary{3,1,0},Boundary{1,2,0}});
    CHECK(closed.size()==2 && closed[0]==Window{1,0,2,4} && closed[1]==Window{3,0,2,4});
    closed=c.close(3);
    CHECK(closed.size()==2 && closed[1]==Window{3,2,3,1});
    auto image=c.snapshot();
    image.slots[1].since=0;
    CHECK(!c.restore(image) && c.now()==3);
    Cadence a(1,6,UINT64_MAX-8);
    CHECK(a.next()>a.now());
    THROWS_AS(std::invalid_argument,a.close(UINT64_MAX));
    Cadence empty(0);
    CHECK(empty.next()==UINT64_MAX && empty.close(1000).empty());
}
void roundtrip(Cadence& c,Membership& m) {
    std::ostringstream os(std::ios::binary);
    ArchiveWriter w(os,{1,1,c.now()});
    auto schedule=c.snapshot();
    auto original=m.snapshot();
    write_cadence(w,1,schedule);
    write_membership(w,2,original);
    w.finish();
    std::istringstream is(os.str(),std::ios::binary);
    ArchiveReader r(is);
    auto times=read_cadence(r,1,m.groups());
    auto owners=read_membership(r,2,m.groups(),m.extent());
    r.finish();
    CHECK(owners==original && times==schedule);
    CHECK(c.restore(std::move(times)) && m.restore(std::move(owners)) && m.audit());
}
void differential() {
    constexpr U32 groups=41,slots=2097;
    MembershipState s{groups,{}};
    for (U32 i=0;i<slots;++i) s.slots.push_back({1,i%groups,1+i%5});
    Membership m(s);
    Cadence c(groups,23);
    std::mt19937 gen(44);
    auto rnd=[&](U32 n){return static_cast<U32>(gen()%n);};
    std::array<Tick,groups> last{};
    std::array<U64,groups> full{},coarse{};
    std::vector<Boundary> changes;
    std::vector<Move> moves;
    for (Tick t=1;t<=500;++t) {
        for (auto a:s.slots) full[a.group]+=a.units;
        changes.clear();
        moves.clear();
        std::array<bool,groups> affected{};
        for (U32 i=0;i<6;++i) {
            const auto slot=i*300+rnd(300);
            auto& a=s.slots[slot];
            const auto to=(a.group+1+rnd(groups-1))%groups;
            moves.push_back({{slot,a.generation},a.group,to});
            affected[a.group]=affected[to]=true;
            a.group=to;
        }
        for (U32 g=0;g<groups;++g) {
            if (rnd(5)==0) {
                U32 period=rnd(2)?1:1+rnd(50);
                changes.push_back({g,period,rnd(period)});
            } else if (affected[g] || t==500) changes.push_back({g});
        }
        std::shuffle(changes.begin(),changes.end(),gen);
        for (auto w:c.close(t,changes)) {
            CHECK(last[w.subject]==w.begin && w.end>w.begin && w.end==t);
            coarse[w.subject]+=(w.end-w.begin)*m.group(w.subject).units;
            CHECK(coarse[w.subject]==full[w.subject]);
            last[w.subject]=w.end;
        }
        std::shuffle(moves.begin(),moves.end(),gen);
        CHECK(m.apply(moves) && m.snapshot()==s && m.audit());
        if (t%41==0) roundtrip(c,m);
    }
    CHECK(full==coarse);
}
void accumulation() {
    Accrual m({3,{{1,0,4},{1,1,3}}});
    CHECK(m.apply(std::array{Increment{0,2},Increment{1,70}}));
    CHECK(m.apply(std::array{Increment{0,5}},std::array{Move{{0,1},0,1}}));
    CHECK(m.value({0,1})==7 && m.value({1,1})==70);
    CHECK(m.apply(std::array{Increment{1,4}}));
    CHECK(m.value({0,1})==11 && m.value({1,1})==74);
    auto saved=m.snapshot();
    CHECK(!m.apply(std::array{Increment{1,1},Increment{1,2}}));
    CHECK(!m.apply(std::array{Increment{4,1}}));
    CHECK(!m.apply(std::array{Increment{0,2}},std::array{Move{{0,1},0,2}}));
    CHECK(m.snapshot()==saved);
    m.grow(3);
    CHECK(m.apply({},std::array{Move{{0,1},1,no_group},Move{{2,1},no_group,1,3}}));
    THROWS_AS(std::out_of_range,m.value({0,1}));
    CHECK(m.value({2,1})==0);
    CHECK(m.apply(std::array{Increment{1,9}},std::array{Move{{0,3},no_group,1,4}}));
    CHECK(m.value({0,3})==0 && m.value({2,1})==9);
    CHECK(m.restore(saved));
    CHECK(!m.apply(std::array{Increment{2,UINT64_MAX}}));
    CHECK(m.snapshot()==saved);
    auto bad=saved; bad.offsets[1]=255;
    CHECK(!m.restore(bad) && m.snapshot()==saved);
    CHECK(m.apply(std::array{Increment{2,UINT64_MAX-saved.bound}}));
    CHECK(!m.apply(std::array{Increment{1,1}}));
    std::ostringstream os(std::ios::binary);
    ArchiveWriter out(os,{1,1,0});
    m.write(out,2); out.finish();
    std::istringstream input(os.str(),std::ios::binary);
    ArchiveReader reader(input);
    auto restored=Accrual::read(reader,2,3,2);
    reader.finish();
    CHECK(restored.snapshot()==m.snapshot());
}
void background_versions() {
    constexpr U32 n=16'385;
    MembershipState initial{5,{}};
    for (U32 i=0;i<n;++i) initial.slots.push_back({1,i%4,1});
    Accrual state(std::move(initial));
    CHECK(state.apply(std::array{Increment{1,7},Increment{3,19}}));
    const auto saved=state.snapshot();
    auto owners=state.membership().freeze();
    auto before=state.freeze();
    CHECK(owners.extent()==n && owners.groups()==5 && state.detached_bytes(before)==0);
    THROWS_AS(std::out_of_range,owners.page(owners.page_count()));
    THROWS_AS(std::out_of_range,state.membership().at(n));
    auto encode=[](auto const& snapshot){
        std::ostringstream bytes(std::ios::binary);
        ArchiveWriter out(bytes,{1,1,4});
        snapshot.write(out,1);
        out.finish();
        return bytes.str();
    };
    const auto image=encode(state);
    std::jthread reader([&] {
        for (U32 i=0;i<16;++i) {
            CHECK(image==encode(before));
            CHECK(owners.snapshot()==saved.index);
        }
    });
    CHECK(state.apply(std::array{Increment{3,2}}));
    CHECK(!state.detached_bytes(before));
    CHECK(state.apply({},std::array{Move{{2047,1},3,4},Move{{2048,1},0,4}}));
    CHECK(state.detached_bytes(before)==2*2048*(sizeof(Assignment)+sizeof(U64)));
    CHECK(state.value({2047,1})==21 && state.value({2048,1})==0);
    auto middle=state.freeze();
    const auto partial=encode(middle);
    for (U32 i=0;i<4096;++i) {
        const auto g=i==2047 || i==2048 ? 4u : i%4;
        CHECK(state.apply({},std::array{Move{{i,1},g,no_group}}));
    }
    state.grow(n+2);
    CHECK(state.apply({},std::array{Move{{n,1},no_group,0,2}}));
    CHECK(!state.apply({},std::array{Move{{n+2,1},no_group,0,1}}));
    CHECK(state.membership().audit() && encode(middle)==partial);
    reader.join();
    CHECK(state.restore(saved));
    CHECK(state.snapshot()==saved && encode(state)==image);
    for (U32 limit:{n-1,n}) {
        std::istringstream ss(image,std::ios::binary);
        ArchiveReader in(ss);
        if (limit<n) THROWS_AS(ArchiveError,Accrual::read(in,1,5,limit));
        else {
            auto restored=Accrual::read(in,1,5,n);
            in.finish();
            CHECK(restored.snapshot()==saved && restored.membership().audit());
        }
    }
}
void reusable_transfers(U32 limit) {
    MembershipScratch scratch(limit);
    for (auto n:{200u,12289u}) {
        MembershipState start{19,{}};
        for (U32 id=0;id<n;++id) start.slots.push_back({1,id/1000,1+id%29});
        Accrual dense(start),reuse(start);
        auto guard=reuse.membership().freeze();
        for (U32 step=0;step<301;++step) {
            std::vector<Move> moves;
            const U32 count=step%3==0?1u:87u;
            for (U32 j=0;j<count;++j) {
                const auto id=((step*113u)+j)%n;
                const auto old=dense.membership().at(id);
                const auto to=static_cast<U32>(draw(317,id,0,step)%19);
                moves.push_back({{id,old.generation},old.group,to,old.group==to?4u:0u});
            }
            std::reverse(moves.begin(),moves.end());
            const std::array inc{Increment{step%19,73}};
            if (step%7==0) {
                moves.push_back(moves[0]);
                CHECK(!reuse.apply(inc,moves,&scratch));
                moves.pop_back();
            }
            CHECK(reuse.apply(inc,moves,&scratch) && dense.apply(inc,moves));
            CHECK(reuse.membership().audit() && reuse.snapshot()==dense.snapshot());
        }
        CHECK(guard.snapshot()==start);
    }
    CHECK(scratch.indexed_batches()==(limit>=19?602u:0u));
}
void indexed_edges() {
    MembershipScratch scratch(4);
    MembershipState start{4,{{1,0,9},{1,0,6},{3,1,5},{1,3,12},{}}};
    Membership index(start);
    const auto guard=index.freeze();
    const Move change{{1,1},0,0,34},remove{{1,1},0,no_group,0};
    const Move a{{0,1},0,1,0},b{{0,1},0,3,0},c{{4,1},no_group,3,51};
    // Duplicate edits into different destinations, reweight vs retirement,
    // enrolment into two destinations, and a stale source generation.
    for (const auto batch:{std::array{a,b},std::array{change,remove},
                           std::array{c,Move{{4,3},no_group,1,1}},
                           std::array{a,Move{{2,1},1,2,4}}}) {
        CHECK(!index.apply(batch,&scratch));
        CHECK(index.snapshot()==start && index.audit() && !scratch.indexed_batches());
    }
    CHECK(index.apply(std::array{remove,a},&scratch));
    CHECK(index.units()==26 && index.audit() && scratch.indexed_batches()==1);
    CHECK(index.apply(std::array{c,Move{{1,3},no_group,2,2}},&scratch));
    CHECK(index.units()==79 && index.audit() && scratch.indexed_batches()==1);
    CHECK(index.apply(std::array{Move{{4,1},3,3,1}},&scratch));
    CHECK(index.units()==29 && index.audit() && scratch.indexed_batches()==2);
    CHECK(guard.snapshot()==start);
}
int main() {
    reusable_transfers(0);
    reusable_transfers(18);
    reusable_transfers(19);
    indexed_edges();
    background_versions();
    accumulation();
    ownership();
    schedule();
    differential();
}
