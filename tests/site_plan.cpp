#include "check.hpp"
#include <meridian/site_plan.hpp>
#include <algorithm>
#include <array>
#include <random>
#include <sstream>

using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
using I32=std::int32_t;

SitePatch roundtrip(const SitePatch& patch,U32 limit=1000) {
    std::ostringstream data(std::ios::binary);
    ArchiveWriter writer(data,{1,2,3});
    patch.write(writer,4);
    writer.finish();
    std::istringstream src(data.str(),std::ios::binary);
    ArchiveReader reader(src);
    auto result=SitePatch::read(reader,4,limit);
    reader.finish();
    CHECK(result==patch);
    return result;
}
void operations() {
    SiteRecord a{{22,-33,31,3,4},7};
    SiteRecord b{{33,5,-8,3,4},8};
    SiteRecord c{{55,-33,31,1,1,-1},91};
    SitePlan site(123,{b,a},{1024,16,5},2);
    THROWS_AS(std::invalid_argument,SitePlan(123,{a,a}));
    CHECK(!site.can_undo() && !site.undo() && !site.redo());
    CHECK(site.records()==std::vector{a,b} && site.grid().occupied()==24);
    const auto blank=roundtrip(site.patch(),0);
    auto moved=a;
    moved.plot.x=b.plot.x; moved.plot.y=b.plot.y;
    auto other=b;
    other.plot.x=a.plot.x; other.plot.y=a.plot.y;
    std::array swap{SiteEdit{b,other},SiteEdit{a,moved}};
    CHECK(site.preview(swap).accepted() && !site.changes());
    const auto conflict=site.apply(std::span{swap}.last(1));
    CHECK(conflict.error==PlacementError::occupied && conflict.occupant==b.plot.id);
    CHECK(!site.can_undo() && !site.changes());
    CHECK(site.apply(swap).accepted() && site.changes()==2);
    CHECK(site.grid().owner(-33,31)==33 && site.grid().owner(5,-8)==22);
    CHECK(site.apply(swap).error==PlacementError::stale);
    CHECK(site.undo() && site.can_redo() && site.patch()==blank);
    CHECK(site.apply(std::array{SiteEdit{}}).error==PlacementError::invalid);
    CHECK(site.apply(std::array{SiteEdit{a,b}}).error==PlacementError::invalid);
    CHECK(site.apply(std::array{swap[0],swap[0]}).error==PlacementError::duplicate);
    CHECK(site.redo() && site.changes()==2);
    CHECK(site.apply(std::array{SiteEdit{std::nullopt,c}}).accepted());
    CHECK(site.changes()==3 && site.grid().owner(-33,31,-1)==55);
    CHECK(site.apply(std::array{SiteEdit{moved,std::nullopt}}).accepted());
    CHECK(site.undo() && site.undo() && !site.undo());
    CHECK(site.changes()==2 && site.can_redo());
    auto patch=roundtrip(site.patch());
    THROWS_AS(ArchiveError,roundtrip(patch,1));
    auto bad=patch;
    ++bad.base;
    CHECK(!site.restore(bad));
    bad=patch;
    ++bad.edits[0].before->token;
    CHECK(!site.restore(bad));
    bad=patch;
    bad.edits[0].after->plot.x=bad.edits[1].after->plot.x;
    bad.edits[0].after->plot.y=bad.edits[1].after->plot.y;
    CHECK(!site.restore(bad));
    bad=patch;
    std::reverse(bad.edits.begin(),bad.edits.end());
    CHECK(!site.restore(bad) && site.can_redo() && site.patch()==patch);
    THROWS_AS(ArchiveError,roundtrip(bad));
    CHECK(site.apply(std::array{SiteEdit{moved,a},SiteEdit{other,b}}).accepted());
    CHECK(!site.can_redo() && site.patch()==blank);
    CHECK(site.restore(patch) && !site.can_undo() && !site.can_redo());
    CHECK(*site.find(22)==moved && *site.find(33)==other);
    SitePlan frozen(123,{a,b},{},0);
    CHECK(frozen.restore(patch) && frozen.records()==site.records());
    CHECK(frozen.apply(std::array{SiteEdit{moved,std::nullopt}}).accepted());
    CHECK(!frozen.undo() && !frozen.find(22));
}
void random_edits() {
    constexpr U32 n=63;
    std::vector<SiteRecord> baseline;
    for (U32 i=0;i<n;++i) baseline.push_back({{i+1,static_cast<I32>(i)-30,0,1,1},i});
    auto state=baseline;
    std::mt19937 rng(8329);
    SitePlan site(92,baseline,{},4096);
    std::vector<std::vector<SiteRecord>> history{state};
    for (U32 step=0;step<1000;++step) {
        const auto a=rng()%n,b=(a+1+rng()%(n-1))%n;
        auto old_a=state[a],old_b=state[b];
        std::swap(state[a].plot.x,state[b].plot.x);
        state[b].token+=3;
        std::array batch{SiteEdit{old_a,state[a]},SiteEdit{old_b,state[b]}};
        std::shuffle(batch.begin(),batch.end(),rng);
        CHECK(site.apply(batch).accepted() && site.records()==state);
        history.push_back(state);
        if (step%73==0) {
            auto patch=roundtrip(site.patch());
            CHECK(patch.edits.size()<=n);
            SitePlan restored(92,baseline);
            CHECK(restored.restore(patch) && restored.records()==state && restored.patch()==patch);
        }
    }
    for (std::size_t i=history.size()-1;i>0;--i)
        CHECK(site.undo() && site.records()==history[i-1]);
    CHECK(!site.changes() && !site.can_undo());
    for (std::size_t i=1;i<history.size();++i)
        CHECK(site.redo() && site.records()==history[i]);
    CHECK(!site.can_redo());
}
int main() {
    operations();
    random_edits();
}
