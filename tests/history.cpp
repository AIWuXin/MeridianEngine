#include "check.hpp"
#include <meridian/history.hpp>
#include <algorithm>
#include <array>
#include <deque>
#include <set>
#include <sstream>

using namespace meridian;
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
std::string encode(const CausalHistory& h,ArchivePacking packing=ArchivePacking::raw,Tick tick=UINT64_MAX) {
    std::ostringstream bytes(std::ios::binary);
    ArchiveWriter out(bytes,{61,1024,tick},packing);
    h.write(out,5);
    out.finish();
    return bytes.str();
}
CausalHistory decode(const std::string& s,HistoryCapacity limit={1000,4096}) {
    std::istringstream input(s,std::ios::binary);
    ArchiveReader in(input);
    auto result=CausalHistory::read(in,5,limit);
    in.finish();
    return result;
}
// Construct well-checksummed invalid graphs. A damaged checksum alone
// would not exercise the chronological or reference validation.
std::string wire(FactId first,U32 count,Tick end,Tick a,Tick b,FactId left,FactId right) {
    std::ostringstream bytes(std::ios::binary);
    ArchiveWriter w(bytes,{1,1,end});
    w.begin({5,1,104});
    w.integer(U32{5});w.integer(U32{8});w.integer(first);w.integer(count);w.integer(U32{2});
    w.integer(a);w.integer(U64{0});w.integer(U64{10});w.integer(U32{1});w.integer(U32{0});
    w.integer(b);w.integer(U64{0});w.integer(U64{20});w.integer(U32{2});w.integer(U32{2});
    w.integer(left);w.integer(right);
    w.end();w.finish();
    return bytes.str();
}
void cases() {
    THROWS_AS(std::invalid_argument,CausalHistory({0,100}));
    CausalHistory h({4,5});
    auto empty=decode(encode(h));
    CHECK(empty.first()==1 && empty.next()==1 && empty.retained()==HistoryCapacity{});
    CHECK(!empty.get(0) && !empty.get(1));
    THROWS_AS(std::out_of_range,h.explain(0));
    THROWS_AS(std::out_of_range,h.explain(1));
    CHECK(h.append({0,8,7,6})==1);
    CHECK(h.append({1,0,1,1},{1})==2);
    CHECK(h.append({1,1,1,1},{1})==3);
    CHECK(h.append({2,2,2,3},{3,2})==4);
    const auto before=encode(h);
    THROWS_AS(std::invalid_argument,h.append({1,2,3,4}));
    THROWS_AS(std::invalid_argument,h.append({3,2,3,4},{3,2,3}));
    THROWS_AS(std::invalid_argument,h.append({3,2,3,4},{1,5}));
    THROWS_AS(std::invalid_argument,h.append({3,2,3,4},{0}));
    THROWS_AS(ArchiveError,encode(h,ArchivePacking::raw,1));
    THROWS_AS(ArchiveError,decode(before,{3,5}));
    THROWS_AS(ArchiveError,decode(before,{4,4}));
    CHECK(before==encode(h) && encode(decode(before))==before);
    CHECK(h.explain(4,0).omitted==std::vector<FactId>{4});
    const auto all=h.explain(4);
    CHECK(all.complete() && all.records.size()==4 && all.records[0].fact==Fact{0,8,7,6});
    CHECK(all.records.back().causes==std::vector<FactId>{2,3});
    auto partial=h.explain(4,2);
    CHECK(!partial.complete() && partial.records.size()==2 && partial.records[0].id==3 &&
        partial.omitted==std::vector<FactId>{1,2});
    CHECK(h.append({2,8,7,6},{2,4})==5);
    // A full link buffer evicts events 1 (zero outgoing edges) and 2.
    CHECK(h.first()==3 && h.retained()==HistoryCapacity{3,5});
    auto after=h.explain(5);
    CHECK(after.records.size()==3 && after.expired==std::vector<FactId>{1,2});
    CHECK(!h.get(1) && h.explain(1).expired==std::vector<FactId>{1});
    CHECK(h.append({2,8,7,6},{1,3})==6);
    CHECK(h.first()==5 && h.retained()==HistoryCapacity{2,4});
    CHECK(h.explain(6).expired==std::vector<FactId>{1,3});
    CHECK(decode(encode(h,ArchivePacking::compact)).explain(6)==h.explain(6));
    CHECK(all.records[0].id==1 && all.records[0].fact.value==7);
    CausalHistory none({1,0});
    CHECK(none.append({1,1,1,1})==1);
    THROWS_AS(std::invalid_argument,none.append({2,1,2,1},{1}));
    CHECK(none.append({1,1,2,1})==2 && none.first()==2);
    CausalHistory many({24,24});
    std::array<FactId,17> parents;
    for (auto& id:parents) id=many.append({1,0,0,0});
    THROWS_AS(std::invalid_argument,many.append({1,0,0,1},parents));
    CHECK(many.append({1,0,0,1},std::span{parents}.first<16>())==18);
    CHECK(many.explain(18).records.size()==17);
}
void malformed() {
    auto legal=decode(wire(2,2,9,8,9,1,2));
    CHECK(legal.first()==2 && legal.next()==4 && legal.explain(3).expired==std::vector<FactId>{1});
    THROWS_AS(ArchiveError,decode(wire(0,2,9,8,9,1,2)));
    THROWS_AS(ArchiveError,decode(wire(2,2,9,8,9,2,1)));
    THROWS_AS(ArchiveError,decode(wire(2,2,9,8,9,2,2)));
    THROWS_AS(ArchiveError,decode(wire(2,2,9,8,9,0,2)));
    THROWS_AS(ArchiveError,decode(wire(2,2,9,8,9,1,3)));
    THROWS_AS(ArchiveError,decode(wire(2,2,9,8,10,1,2)));
    THROWS_AS(ArchiveError,decode(wire(2,2,9,8,7,1,2)));
    THROWS_AS(ArchiveError,decode(wire(2,1,9,8,9,1,2)));
    THROWS_AS(ArchiveError,decode(wire(UINT64_MAX-1,2,9,8,9,1,2)));
    auto last=decode(wire(UINT64_MAX-2,2,9,8,9,1,2));
    THROWS_AS(std::overflow_error,last.append({10,0,0,0}));
    CHECK(last.get(UINT64_MAX-1)->value==20 && !last.get(UINT64_MAX));
}
void randomized(HistoryCapacity cap) {
    CausalHistory history(cap);
    const auto storage=history.storage_bytes();
    std::deque<Evidence> window;
    U32 used=0;
    for (FactId i=1;i<=20'000;++i) {
        const auto seed=draw(15,i,33,0);
        const Fact data{i/5,seed,seed%65536,static_cast<U32>(seed)};
        std::set<FactId> causes;
        auto degree=seed%(std::min(cap.links,CausalHistory::max_causes)+1);
        if (i>1) for (U32 j=0;j<degree;++j)
            causes.insert((i-1)-draw(i,seed,10,j)%std::min<FactId>(i-1,100));
        Evidence next{i,data,{causes.begin(),causes.end()}};
        auto ids=next.causes;
        std::reverse(ids.begin(),ids.end());
        CHECK(history.append(data,ids)==i);
        used+=static_cast<U32>(ids.size());
        window.push_back(next);
        while (window.size()>cap.facts || used>cap.links) {
            used-=static_cast<U32>(window.front().causes.size());
            window.pop_front();
        }
        CHECK(history.retained().facts==window.size() && history.retained().links==used &&
            history.first()==window.front().id && history.storage_bytes()==storage);
        if (i%103==0) {
            auto clone=decode(encode(history,ArchivePacking::compact));
            CHECK(encode(clone)==encode(history));
            history=std::move(clone);
        }
        if (i%7) continue;
        // Independent reverse scan, no traversal priority queue.
        std::set<FactId> wanted{i};
        Explanation oracle;
        for (auto it=window.rbegin();it!=window.rend();++it) {
            if (!wanted.erase(it->id)) continue;
            oracle.records.push_back(*it);
            wanted.insert(it->causes.begin(),it->causes.end());
        }
        oracle.expired.assign(wanted.begin(),wanted.end());
        std::reverse(oracle.records.begin(),oracle.records.end());
        CHECK(history.explain(i,cap.facts)==oracle);
    }
}
}
int main() {
    cases();
    malformed();
    randomized({1,0});randomized({3,1});randomized({17,14});randomized({97,96});randomized({211,3000});
}
