#include "check.hpp"
#include <meridian/access_codec.hpp>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {
using namespace meridian;
using namespace meridian::planet;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr SaveInfo outer{3,129,9'000'000'000};
constexpr U32 tag=15;
template<class Fn>
std::string encode(Fn write,ArchivePacking kind=ArchivePacking::raw) {
    std::ostringstream disk(std::ios::binary);
    ArchiveWriter writer(disk,outer,kind);
    write(writer);
    writer.finish();
    return disk.str();
}
std::string store(const AccessFlowState& state,ArchivePacking kind=ArchivePacking::raw) {
    return encode([&](auto& w){write_access_flow(w,tag,state);},kind);
}
AccessFlow load(const std::string& bytes,AccessFlowLimits limits={}) {
    std::istringstream disk(bytes,std::ios::binary);
    ArchiveReader r(disk);
    CHECK(r.info()==outer);
    auto f=read_access_flow(r,tag,limits);
    r.finish();
    return f;
}

void equal(const AccessFlow& f,const AccessFlow& g) {
    CHECK(f.counts()==g.counts() && f.next_action()==g.next_action());
    auto a=f.snapshot(),b=g.snapshot();
    CHECK(a.now==b.now && a.slots==b.slots && a.visits==b.visits);
    CHECK(a.grid.width()==b.grid.width() && a.grid.height()==b.grid.height() &&
          a.grid.spherical()==b.grid.spherical());
    CHECK(a.cells==b.cells && a.quota==b.quota);
    for (U32 i=0;i<a.grid.size();++i) {
        CHECK(f.field().labels()[i]==g.field().labels()[i]);
        CHECK(f.queue_size(i)==g.queue_size(i));
    }
}
void resume(Lattice grid,U32 slots) {
    const auto n=grid.size();
    std::vector<TravelCell> cells(n);
    std::vector<U32> quota(n);
    for (U32 i=0;i<n;++i) {
        cells[i]={1+i%7,i%19==0};
        quota[i]=1+i%3;
    }
    AccessFlow original(grid,cells,quota,slots);
    const auto origin=grid.spherical()?grid.index(Cell{Face::px,grid.cell(0).level,0,0}):0;
    // The near side of a seam has high effort. The terminal just across it
    // attracts a committed hop even if it becomes blocked before arrival.
    const auto end=grid.neighbors(origin)[grid.spherical()?0:1];
    CHECK(end<n);
    auto set=[&](U32 i,TravelCell cell,U32 limit) {
        CHECK(original.apply(std::array{FlowEdit{{i,cells[i],cell},quota[i],limit}}));
        cells[i]=cell;
        quota[i]=limit;
    };
    for (auto i:grid.neighbors(origin))
        if (i<n && i!=end && cells[i].terminal) set(i,{1,false},quota[i]);
    set(origin,{12,false},2);
    set(end,{1,true},3);
    for (U32 i=0;i<slots-1;++i) CHECK(original.submit(i,origin));
    CHECK(original.step().empty());
    const auto* first=original.find(0);
    CHECK(first && first->to==end && first->stage==VisitStage::moving);
    set(end,{0,false},0);
    set(origin,{12,false},0);
    CHECK(original.submit(slots-1,origin));
    CHECK(original.counts().moving==2 && original.counts().pending==1 &&
          original.counts().stalled==slots-3);
    const auto snapshot=original.snapshot();
    const auto plain=store(snapshot),compressed=store(snapshot,ArchivePacking::compact);
    CHECK(plain.size()==76+28+8ULL*n+(n+7)/8+53ULL*slots);
    THROWS_AS(ArchiveError,load(plain,{n-1,slots,slots}));
    THROWS_AS(ArchiveError,load(compressed,{n,slots-1,slots}));
    THROWS_AS(ArchiveError,load(plain,{n,slots,slots-1}));
    auto next=load(compressed,{n,slots,slots});
    auto raw=load(plain,{n,slots,slots});
    equal(original,next);
    equal(original,raw);
    CHECK(store(next.snapshot())==plain);
    const auto changes=std::array{FlowEdit{{end,cells[end],{1,true}},0,70},
                                  FlowEdit{{origin,cells[origin],{12,false}},0,25}};
    U32 total=0;
    for (U32 tick=1;tick<300 && original.counts().total();++tick) {
        if (tick==16) {
            CHECK(original.apply(changes));
            CHECK(next.apply(changes));
            CHECK(raw.apply(changes));
        }
        const auto due=original.step();
        auto b=next.step(),c=raw.step();
        CHECK(std::ranges::equal(due,b) && std::ranges::equal(due,c));
        total+=static_cast<U32>(due.size());
        if (tick==8 || tick==18) {
            equal(original,next);
            next=load(store(next.snapshot(),ArchivePacking::compact));
        }
    }
    CHECK(total==slots);
    equal(original,next);
    CHECK(store(next.snapshot())==store(original.snapshot()));
}

void invalid() {
    // Correctly checksummed containers with deliberately invalid fields.
    auto bad=[](U32 kind,U32 w,U32 h,U32 count,U64 now,std::uint8_t bits,
                std::uint8_t stage,U32 id=0) {
        return encode([&](ArchiveWriter& a){
            a.begin({tag,1,90});
            a.array<U32>(std::array{kind,w,h,1u,count});
            a.integer(now);
            a.array<U32>(std::array{1u,1u});
            a.integer(bits);
            a.array<U32>(std::array{id,0u,no_cell});
            a.integer(stage);
            a.array<U64>(std::array<U64,5>{});
            a.end();
        });
    };
    auto ok=bad(255,1,1,1,0,1,0);
    auto f=load(ok);
    CHECK(f.counts().pending==1 && store(f.snapshot())==ok);
    for (auto kind:{0u,1u,15u,32u,254u,256u,UINT32_MAX})
        THROWS_AS(ArchiveError,load(bad(kind,1,1,1,0,1,0)));
    for (auto w:{0u,2u,UINT32_MAX})
        THROWS_AS(ArchiveError,load(bad(255,w,1,1,0,1,0)));
    THROWS_AS(ArchiveError,load(bad(255,1,1,0,0,1,0)));
    THROWS_AS(ArchiveError,load(bad(255,1,1,1,0,3,0)));
    THROWS_AS(ArchiveError,load(bad(255,1,1,1,UINT64_MAX,1,0)));
    THROWS_AS(ArchiveError,load(bad(255,1,1,1,1,1,0)));
    THROWS_AS(ArchiveError,load(bad(255,1,1,1,0,1,0,1)));
    for (std::uint8_t stage:std::array<std::uint8_t,4>{1,2,3,255})
        THROWS_AS(ArchiveError,load(bad(255,1,1,1,0,1,stage)));
    for (std::size_t i=0;i<ok.size();++i) {
        auto altered=ok;
        altered[i]^=1;
        THROWS_AS(ArchiveError,load(altered));
        THROWS_AS(ArchiveError,load(ok.substr(0,i)));
    }
    THROWS_AS(ArchiveError,load(ok+"X"));
    auto s=f.snapshot();
    s.visits[0].cell=1;
    THROWS_AS(ArchiveError,store(s));
    THROWS_AS(std::invalid_argument,AccessFlow{s});
    CHECK(!f.restore(s) && store(f.snapshot())==ok);
    s=f.snapshot();
    s.visits[0].stage=VisitStage::queued;
    THROWS_AS(ArchiveError,load(store(s)));
    s=f.snapshot();
    s.slots=2;
    const auto clone=s.visits[0];
    s.visits.push_back(clone);
    THROWS_AS(ArchiveError,store(s));
    s=f.snapshot();
    s.quota.clear();
    THROWS_AS(ArchiveError,store(s));
    CHECK(f.step().size()==1);
}

void empty() {
    for (const auto grid:{Lattice::rectangle(1,1),Lattice::rectangle(32,32),
                           Lattice::globe(0),Lattice::globe(5)}) {
        std::vector<TravelCell> cells(grid.size(),TravelCell{UINT32_MAX,false});
        cells.back().terminal=true;
        AccessFlow f(grid,cells,std::vector<U32>(cells.size(),UINT32_MAX),0);
        CHECK(f.skip_to(8'000'000'000ULL));
        auto other=load(store(f.snapshot(),ArchivePacking::compact),{grid.size(),0,0});
        equal(f,other);
    }
}
}
int main() {
    empty();
    invalid();
    resume(Lattice::rectangle(41,25),1023);
    resume(Lattice::globe(4),1024);
    resume(Lattice::rectangle(31,33),1025);
    resume(Lattice::globe(3),2051);
    std::cout<<"service_archives=4 seam=1 pending=1 waiting=1 moving=1 bytes_checked=166 result=PASS\n";
}
