#include "check.hpp"
#include <meridian/site_plan.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <random>
#include <thread>

using namespace meridian;
using I32=std::int32_t;
using I64=std::int64_t;
using U32=std::uint32_t;
using U64=std::uint64_t;
using Rows=std::vector<SiteRecord>;
void oracle(const SiteView& view,SiteBox b,const Rows& all) {
    SiteCoverage totals;
    Rows wanted,got{{{54,1,2,1,2},44}};
    for (auto& r:all) {
        auto& p=r.plot;
        const auto w=std::min(I64{b.x1}+1,I64{p.x}+p.width)-std::max(b.x0,p.x);
        const auto h=std::min(I64{b.y1}+1,I64{p.y}+p.height)-std::max(b.y0,p.y);
        if (w<=0 || h<=0) continue;
        totals.cells+=static_cast<U64>(w*h);
        ++totals.plots;
        wanted.push_back(r);
    }
    CHECK(view.coverage(b)==totals);
    auto s=view.query(b,got);
    CHECK(s.pages<=view.pages() && s.tested<=all.size());
    std::sort(got.begin(),got.end(),[](auto& a,auto& c){return a.plot.id<c.plot.id;});
    CHECK(got==wanted);
}
void limits() {
    SiteView before;
    Rows rows{{{1,INT32_MIN,INT32_MIN,1,2},0},{{2,-95,-1,196,2},15},
        {{3,-1,-33,2,66,1},11},{{4,INT32_MAX-2,INT32_MAX,3,1},0},
        {{UINT64_MAX,64,64,32,32},33}};
    SiteView frozen;
    {
        SitePlan plan(7,rows);
        frozen=plan.view();
        CHECK(frozen.pages()==5 && frozen.coverage()==SiteCoverage{1553,5});
        CHECK(frozen.shared_pages(plan.view())==5 && frozen.bytes()>rows.size()*sizeof(SiteRecord));
        CHECK(frozen.at(0,0)==rows[1] && frozen.at(0,0,1)==rows[2]);
        CHECK(!frozen.at(101,0));
        CHECK(frozen.at(INT32_MAX,INT32_MAX)==rows[3]);
        CHECK(frozen.at(INT32_MIN,INT32_MIN+1)==rows[0]);
        auto moved=rows[1];
        moved.plot.x=122;
        auto changed=rows[4];
        changed.token=18;
        SiteRecord building{{42,1,30,3,4},6};
        auto rejected=building;
        rejected.plot.y=-1;
        CHECK(plan.apply(std::array{SiteEdit{{},rejected}}).error==PlacementError::occupied);
        CHECK(plan.view().shared_pages(frozen)==5 && plan.view().changes_from(frozen).empty());
        std::array batch{SiteEdit{rows[1],moved},SiteEdit{rows[2],{}},
                         SiteEdit{{},building},SiteEdit{rows[4],changed}};
        CHECK(plan.apply(batch).accepted());
        const auto after=plan.view();
        CHECK(after.changes_from(frozen)==std::vector<SiteEdit>(batch.begin(),batch.end()));
        CHECK(after.shared_pages(frozen)==2);
        CHECK(plan.undo() && plan.view().changes_from(frozen).empty());
        CHECK(plan.redo() && plan.view().changes_from(after).empty());
        const auto save=plan.patch();
        auto identical=plan.view();
        CHECK(plan.restore(save) && plan.view().shared_pages(identical)==identical.pages());
        CHECK(plan.restore({7,{}}) && plan.view().changes_from(frozen).empty());
        CHECK(plan.restore(save));
        CHECK(plan.view().changes_from(frozen)==save.edits);
        for (auto& e:batch) std::swap(e.before,e.after);
        CHECK(frozen.changes_from(after)==std::vector<SiteEdit>(batch.begin(),batch.end()));
        CHECK(frozen.changes_from(before).size()==rows.size());
        CHECK(before.changes_from(frozen).size()==rows.size());
        CHECK(!before.at(0,0) && !before.bytes());
    }
    oracle(frozen,{},rows);
    oracle(frozen,{2,2,1,3},rows);
    oracle(frozen,{-1,-1,0,0},rows);
    oracle(frozen,{INT32_MIN,INT32_MIN,64,64},rows);
    oracle(frozen,{34,0,INT32_MAX,INT32_MAX},rows);
    oracle(before,{},{});
}
void random_edits() {
    std::mt19937 rng(5485);
    auto random=[&](int max){return static_cast<int>(rng()%max);};
    Rows original;
    for (int i=-21;i<21;++i) for (int j=-21;j<21;++j)
        original.push_back({{original.size()+1,i*12-1,j*12-1,U32(rng()%12+1),U32(rng()%12+1),
            random(3)-1},rng()});
    auto records=original;
    SitePlan plan(8728,records);
    const auto initial=plan.view();
    std::vector<std::pair<SiteView,Rows>> saved;
    for (int step=0;step<900;++step) {
        const auto old=plan.view();
        auto a=rng()%records.size(),b=(a+1+rng()%(records.size()-1))%records.size();
        auto& x=records[a]; auto& y=records[b];
        const auto prev_x=x,prev_y=y;
        std::swap(x.plot.x,y.plot.x);
        std::swap(x.plot.y,y.plot.y);
        ++x.token;
        std::vector batch{SiteEdit{prev_x,x},SiteEdit{prev_y,y}};
        CHECK(plan.apply(batch).accepted());
        if (a>b) std::swap(batch[0],batch[1]);
        auto next=plan.view();
        CHECK(next.shared_pages(old)+2>=old.pages());
        CHECK(next.changes_from(old)==batch);
        const auto i=random(660)-330,j=random(660)-330;
        oracle(next,{i,j,i+random(90),j+random(90)},records);
        CHECK(next.at(x.plot.x,x.plot.y,x.plot.layer)==x);
        CHECK(next.coverage()==SiteCoverage{plan.grid().occupied(),static_cast<U32>(records.size())});
        if (step%97==0) {
            CHECK(plan.records()==records);
            CHECK(next.changes_from(initial)==plan.patch().edits);
            auto rev=plan.patch();
            saved.emplace_back(next,records);
            auto& [earlier,then]=saved[rng()%saved.size()];
            SitePatch reload{8728,earlier.changes_from(initial)};
            CHECK(plan.restore(reload) && plan.records()==then);
            CHECK(plan.view().changes_from(earlier).empty());
            CHECK(plan.restore(rev) && plan.view().changes_from(next).empty());
        }
    }
    for (auto& [snap,expected]:saved) oracle(snap,{},expected);
    oracle(initial,{},original);
}
void concurrent() {
    SitePlan plan;
    auto empty=plan.view();
    SiteRecord row{{1,-1,4,128,3},78};
    CHECK(plan.apply(std::array{SiteEdit{{},row}}).accepted());
    std::atomic<bool> start=false;
    std::jthread reader([&,old=plan.view()](){
        while (!start.load()) std::this_thread::yield();
        for (int k=0;k<4000;++k) {
            CHECK(old.at(125,5)==row && old.coverage().cells==384);
            CHECK(old.changes_from(empty)==std::vector{SiteEdit{{},row}});
        }
    });
    start=true;
    for (int k=0;k<500;++k) {
        CHECK(plan.undo() && plan.view().pages()==0);
        CHECK(plan.redo() && plan.view().at(125,6)==row);
    }
}
int main() {
    limits();
    random_edits();
    concurrent();
}
