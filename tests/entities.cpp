#include "check.hpp"
#include <meridian/codec.hpp>
#include <meridian/entities.hpp>
#include <algorithm>
#include <array>
#include <random>
#include <set>
#include <sstream>
#include <tuple>

namespace {
using namespace meridian;
using U=std::uint32_t;
std::string write(const Entities& db) {
    std::ostringstream out(std::ios::binary);
    ArchiveWriter w(out,{1,2,3});
    U tag=4;
    db.freeze().write(w,tag);
    w.finish();
    CHECK(tag==9);
    return out.str();
}
Entities read(std::string data,EntityLimits limits={}) {
    std::istringstream stream(std::move(data),std::ios::binary);
    ArchiveReader r(stream);
    U tag=4;
    auto db=Entities::read(r,tag,limits);
    r.finish();
    return db;
}
// A canonical single-slot fixture reaches the final generation without
// needing billions of setup writes. Its zero tombstone is never reusable.
void last_generation() {
    Table<std::uint64_t,U> rows;
    rows.append(1);
    rows.column<0>()[0]=23;
    rows.column<1>()[0]=1;
    auto image=rows.image();
    image.generations[0]=UINT32_MAX;
    CHECK(rows.restore(std::move(image)));
    std::ostringstream output(std::ios::binary);
    ArchiveWriter w(output,{1,2,3});
    w.begin({4,1,20});
    w.integer<U>(7);
    w.integer<std::uint64_t>(91);
    w.integer<std::uint64_t>(24);
    w.end();
    write_table(w,5,rows);
    write_membership(w,6,{1,{{UINT32_MAX,0,1}}});
    w.begin({7,1,0});w.end();
    w.begin({8,1,0});w.end();
    w.finish();
    auto db=read(output.str());
    const auto frozen=db.freeze();
    const auto oldest=frozen.find({7,23});
    CHECK(oldest.handle==Handle{0,UINT32_MAX});
    const auto edit=db.apply({std::array{Spawn{2,0}},std::array{oldest}});
    CHECK(edit && edit->created.front().handle==Handle{1,1} && !edit->reused_slots);
    auto restored=read(write(db));
    const auto v=restored.freeze();
    CHECK(!v.contains(oldest) && !v.at(0).domain && !v.find({7,23}).domain && frozen.contains(oldest));
    CHECK(v.row(v.at(1))->id==Identity{7,24} && v.membership().audit());
    CHECK(restored.apply({std::array{Spawn{1,0}}})->created.front().handle.slot==2);
}
void lifecycle() {
    THROWS_AS(std::invalid_argument,Entities(0,1));
    THROWS_AS(std::invalid_argument,Entities(3,0));
    Entities db(7,5),other(8,5);
    const std::vector<Spawn> spawn(4100,Spawn{2,0});
    const auto first=db.apply({spawn})->created;
    const auto wrong=other.apply({spawn})->created[0];
    const auto a=first[0],b=first[2048],c=first.back();
    const auto initial=db.freeze();
    CHECK(a.handle==wrong.handle && !initial.contains(wrong) && !initial.row(wrong));
    CHECK(!db.apply({{},std::array{wrong}}));
    CHECK(!db.apply({{},std::array{b,b}}));
    CHECK(!db.apply({std::array{Spawn{0,1}}}));
    CHECK(!db.apply({{},{},std::array{TransferGroup{b,0,1},TransferGroup{b,0,2}}}));
    CHECK(!db.apply({{},{},std::array{TransferGroup{a,1,2}}}));
    CHECK(!db.apply({{},{},{},std::array{ComponentEdit{a,4,1},ComponentEdit{a,4,2}}}));
    CHECK(!db.apply({{},{},{},{},std::array{RelationEdit{a,a,1}}}));
    CHECK(!db.apply({{},{},{},{},std::array{RelationEdit{a,wrong,1}}}));
    CHECK(!db.apply({{},{},{},{},std::array{RelationEdit{a,b,0}}}));
    CHECK(!db.apply({{},{},{},{},std::array{RelationEdit{a,b,3},RelationEdit{a,b,3,false}}}));
    CHECK(db.freeze().revision()==initial.revision());
    const std::array<RelationEdit,6> edges{{{a,b,5},{a,b,3},{a,b,3},{b,c,5},{c,b,5},{c,a,6}}};
    const std::array<ComponentEdit,3> fields{{{b,9,-17},{b,9,-17},{a,1,0}}};
    CHECK(db.apply({{},{},std::array{TransferGroup{a,0,2}},fields,edges}));
    auto old=db.freeze();
    CHECK(initial.row(a)->group==0 && old.row(a)->group==2 && old.membership().audit());
    CHECK(old.outgoing(a).size()==2 && old.incoming(b).size()==3);
    CHECK(old.incoming(b,5)==std::vector<Neighbour>{{5,a},{5,c}});
    CHECK(old.storage().components==2 && old.storage().relations==5);
    const auto before=write(db);
    auto loaded=read(before);
    CHECK(before==write(loaded));
    CHECK(loaded.freeze().incoming(b)==old.incoming(b));
    THROWS_AS(ArchiveError,read(before,{4000,5}));
    THROWS_AS(ArchiveError,read(before,{5000,5,30,4}));
    THROWS_AS(ArchiveError,read(before.substr(0,before.size()-1)));
    const auto id=old.row(b)->id;
    CHECK(!db.apply({{},std::array{b},{},{},std::array{RelationEdit{a,b,3,false}}}));
    CHECK(!db.apply({{},std::array{b},{},std::array{ComponentEdit{b,9,{}}}}));
    const auto changed=db.apply({std::array{Spawn{3,4}},std::array{b,c},{},std::array{ComponentEdit{a,1,{}}}});
    CHECK(changed && changed->reused_slots==1 && changed->removed_relations==5);
    const auto now=db.freeze();
    const auto d=changed->created.front();
    CHECK(d.handle.slot==c.handle.slot && now.row(d)->id.serial==4101);
    CHECK(!now.at(2048).domain && !now.contains(b) && !now.find(id).domain);
    CHECK(!now.find({8,1}).domain && now.find({7,1})==a && old.find(id)==b);
    CHECK(!now.component(a,1) && !now.component(d,9) && old.component(b,9)==-17);
    CHECK(!now.storage().relations && !now.storage().components && now.membership().audit());
    CHECK(old.outgoing(b).size()==1 && !now.row(c));
    auto copy=read(write(db));
    CHECK(db.apply({spawn})->created==copy.apply({spawn})->created);
    CHECK(write(copy)==write(db));
    U n=0,last=0;
    copy.freeze().each([&](EntityRow row) {
        CHECK(!n || row.entity.handle.slot>last);
        ++n;
        last=row.entity.handle.slot;
    });
    CHECK(n==copy.freeze().size());
}
void random_graph() {
    constexpr U n=520;
    std::mt19937 rng(8127);
    Entities graph(11,4);
    CHECK(graph.apply({std::vector<Spawn>(n,{9,2})}));
    std::set<std::tuple<U,U,U>> brute;
    for (U batch=0;batch<140;++batch) {
        const auto v=graph.freeze();
        std::vector<RelationEdit> edits;
        for (int j=0;j<40;++j) {
            U a=rng()%n,b=rng()%n;
            if (a==b) b=(b+1)%n;
            const U t=1+rng()%4;
            if (batch%4==3 && !brute.empty()) {
                const auto [src,type,dst]=*brute.begin();
                edits.push_back({v.at(src),v.at(dst),type,false});
                brute.erase(brute.begin());
            } else {
                edits.push_back({v.at(a),v.at(b),t});
                brute.insert({a,t,b});
            }
        }
        CHECK(graph.apply({{},{},{},{},edits}));
        if (batch%5==0) {
            const U retired=rng()%n;
            CHECK(graph.apply({std::array{Spawn{1,3}},std::array{v.at(retired)}}));
            std::erase_if(brute,[&](auto e){return std::get<0>(e)==retired || std::get<2>(e)==retired;});
        }
        if (batch%15==0) graph=read(write(graph));
        const auto current=graph.freeze();
        CHECK(current.storage().relations==brute.size());
        std::vector<std::vector<Neighbour>> f(n),r(n);
        for (const auto& [from,type,to]:brute) {
            f[from].push_back({type,current.at(to)});
            r[to].push_back({type,current.at(from)});
        }
        for (U i=0;i<n;++i) {
            std::sort(r[i].begin(),r[i].end(),[](Neighbour a,Neighbour b) {
                return std::tie(a.type,a.entity.handle.slot)<std::tie(b.type,b.entity.handle.slot);
            });
            CHECK(f[i]==current.outgoing(current.at(i)) && r[i]==current.incoming(current.at(i)));
        }
    }
}
}
int main() {
    last_generation();
    lifecycle();
    random_graph();
}
