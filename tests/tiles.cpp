#include "check.hpp"
#include <meridian/tiles.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <random>
#include <stdexcept>
#include <unordered_set>
#include <vector>

using namespace meridian::planet;
using U64 = std::uint64_t;
using U32 = std::uint32_t;
constexpr double radius = 6'371'000;

std::size_t coverage(const Camera& c, const Tiles& map, std::span<const U64> storage) {
    auto tiles = map.visible();
    CHECK(!tiles.empty());
    std::unordered_set<U64> leaves;
    for (auto& t : tiles) {
        CHECK(t.slot < storage.size() && storage[t.slot] == t.source().key());
        if (t.inherited) CHECK(t.cell.level && !t.parent_weight && t.source()==t.cell.parent());
        if (t.parent_weight) {
            CHECK(t.cell.level && t.parent_slot<storage.size() && t.parent_slot!=t.slot &&
                  storage[t.parent_slot]==t.cell.parent().key());
            CHECK(t.parent_weight>0 && t.parent_weight<=1);
        }
        CHECK(leaves.emplace(t.cell.key()).second);
    }
    for (auto& t : tiles) {
        auto a = t.cell;
        while (a.level) {
            a = a.parent();
            CHECK(!leaves.contains(a.key()));
        }
    }
    std::size_t samples = 0;
    for (int j = 0; j <= 10; ++j)
        for (int i = 0; i <= 16; ++i) {
            const auto ray = c.pick({c.viewport().width*i/16.,c.viewport().height*j/10.});
            if (!ray) continue;
            ++samples;
            auto cell = Cell::locate(*ray,28);
            while (!leaves.contains(cell.key())) {
                CHECK(cell.level != 0);
                cell = cell.parent();
            }
        }
    return samples;
}

void stressed(U32 slots, U32 frames, bool predict=false,bool progressive=false) {
    TileBudget budget;
    budget.slots = slots;
    budget.max_pending = 13;
    budget.buffered_prefetch=predict;
    budget.progressive=progressive;
    budget.blend_px=predict?.2:0;
    budget.max_level = 20;
    Tiles map(budget);
    std::vector<U64> storage(slots,UINT64_MAX);
    for (U32 i = 0; i < 6; ++i) storage[i] = Cell{static_cast<Face>(i),0,0,0}.key();
    Camera c(radius,{1920,1080},{},Frame{{1,1,1}});
    std::mt19937 rng(464);
    struct Job { TileRequest ticket; U32 due; };
    std::vector<Job> jobs;
    std::size_t samples = 0;
    for (U32 frame = 0; frame < frames; ++frame) {
        c.set_zoom(8.-9.7*std::cos(frame*.041));
        if (frame%127 < 42) c.orbit({1,-1,.3},.013);
        if (frame%61 == 40) map.invalidate(Cell::locate(c.frame().center(),15));
        Camera next=c;
        next.set_zoom(8.-9.7*std::cos((frame+7)*.041));
        if (frame%13==0) next.orbit({0,1,0},1.31);
        Camera distant=next;
        distant.orbit({1,.1,.9},.68);
        auto requests = predict && frame%4 ? map.plan_path(c,5,std::array{next,next,distant})
                                          : map.plan(c,5,predict?&next:nullptr);
        CHECK(requests.size() <= 5);
        std::unordered_set<U64> distinct;
        for (auto r : requests) {
            CHECK(distinct.emplace(r.cell.key()).second);
            CHECK(map.wanted(r));
            jobs.push_back({r,frame+static_cast<U32>(rng()%6)});
        }
        std::shuffle(jobs.begin(),jobs.end(),rng);
        std::erase_if(jobs,[&](Job job) {
            if (job.due > frame) return false;
            if (rng() % 17 == 0) {
                map.fail(job.ticket);
                CHECK(!map.wanted(job.ticket));
            } else {
                const bool current = map.wanted(job.ticket);
                auto slot = map.complete(job.ticket);
                CHECK(current == slot.has_value());
                if (slot) {
                    CHECK(*slot < slots);
                    storage[*slot] = job.ticket.cell.key();
                }
            }
            return true;
        });
        auto stats = map.stats();
        CHECK(stats.pending <= budget.max_pending && stats.resident <= slots &&
              stats.pinned <= stats.resident && stats.draws<=slots &&
              stats.draws <= stats.pinned+stats.inherited);
        CHECK(stats.inherited==static_cast<U32>(std::ranges::count_if(map.visible(),
            [](const TileRef& ref){return ref.inherited;})));
        samples += coverage(c,map,storage);
    }
    const auto stats = map.stats();
    std::printf("slots=%u frames=%u ground_samples=%zu loaded=%llu evicted=%llu canceled=%llu late=%llu\n",
        slots,frames,samples,static_cast<unsigned long long>(stats.loaded),
        static_cast<unsigned long long>(stats.evicted),
        static_cast<unsigned long long>(stats.canceled),static_cast<unsigned long long>(stats.late));
    if (slots > 6) CHECK(stats.loaded && stats.evicted && stats.canceled && stats.late);
}

void refine() {
    Camera c(radius,{1920,1080});
    c.set_zoom(-1.5);
    TileBudget budget;
    budget.slots = 4096;
    budget.max_pending = 128;
    Tiles map(budget);
    for (int i = 0; i < 200; ++i) {
        auto requests = map.plan(c,128);
        if (requests.empty()) break;
        for (auto r : requests) CHECK(map.complete(r));
    }
    CHECK(!map.stats().fallbacks && !map.stats().budget_limited);
    CHECK(std::any_of(map.visible().begin(),map.visible().end(),
        [&](auto& t) { return t.cell.level == budget.max_level; }));
    const auto edit = map.visible().front().cell;
    map.invalidate(edit);
    auto tickets = map.plan(c,128);
    CHECK(!tickets.empty());
    CHECK(std::any_of(map.visible().begin(),map.visible().end(),
        [&](auto& t) { return t.cell == edit && t.stale; }));
    auto old = tickets.front();
    map.invalidate(edit);
    CHECK(!map.complete(old));
    for (auto r : map.plan(c,128)) CHECK(map.complete(r));
    map.plan(c,0);
    CHECK(std::none_of(map.visible().begin(),map.visible().end(),
        [](auto& t) { return t.stale; }));
    c.set_zoom(17.7);
    auto first = map.plan(c,4);
    if (!first.empty()) {
        auto r = first.front();
        map.fail(r);
        CHECK(!map.wanted(r));
        CHECK(!map.complete(r));
    }
}
void fixed_coverage() {
    Camera camera(radius,{1920,1080});
    std::vector<Cell> blocks;
    for (auto v:{Vec{1,1,1},Vec{0,-1,0},Vec{0,1,1},Vec{1,0,-1}}) {
        camera.focus(Frame(v));
        for (int i=0;i<=18;++i) {
            camera.set_zoom(i-.3);
            const auto level=static_cast<std::uint8_t>(18-i);
            CHECK(cover(camera,level,72.,2048,blocks));
            std::unordered_set<U64> keys;
            for (auto c:blocks) CHECK(c.level==level && keys.insert(c.key()).second);
            for (int j=-1;j<17;++j) for(int k=-1;k<10;++k) {
                auto p=camera.pick({60.+j*120.,60.+k*120.});
                if (p) CHECK(keys.contains(Cell::locate(*p,level).key()));
            }
        }
    }
    CHECK(!cover(camera,25,100.,10,blocks) && blocks.empty());
    THROWS_AS(std::invalid_argument,cover(camera,29,0.,800,blocks));
}
void face_intervals() {
    // Probe a rotated orthographic footprint independently through inverse
    // projection, including exact face seams, the limb and centimeter cells.
    std::mt19937 rng(73);
    auto sample=[&] {return static_cast<double>(rng())/std::mt19937::max();};
    std::vector<Cell> blocks;
    std::size_t tested=0;
    for (unsigned k=0;k<348;++k) {
        const auto depth=static_cast<std::uint8_t>(k%29);
        const auto face=static_cast<Face>((k/29)%6);
        const Cell root{face,0,0,0};
        const auto aim=k<174?root.sample(1.,k%2?.5:1.):root.sample(sample(),sample());
        Frame frame(aim);
        frame=frame.rotated(aim,2*std::numbers::pi*sample());
        const auto viewport=k%2?Viewport{962,421}:Viewport{307,741};
        Lens lens;
        lens.base_span=radius*(1.25+3*sample())/(1u<<depth);
        lens.flatten_end=-1.5*sample();
        lens.upright_start=2.*sample()+.02;
        Camera camera(radius,viewport,lens,frame);
        const double pad=k%3?0.:31.;
        CHECK(cover(camera,depth,pad,4096,blocks));
        std::unordered_set<U64> keys;
        for (auto c:blocks) CHECK(c.level==depth && keys.insert(c.key()).second);
        for (unsigned y=0;y<=16;++y) for (unsigned x=0;x<=24;++x) {
            const auto p=camera.pick({(viewport.width+2*pad)*x/24.-pad,
                                      (viewport.height+2*pad)*y/16.-pad});
            if (p) {
                CHECK(keys.contains(Cell::locate(*p,depth).key()));
                ++tested;
            }
        }
    }
    CHECK(tested>120'000);
    std::printf("rotated_face_samples=%zu max_level=28\n",tested);
}
void prediction() {
    TileBudget b;
    b.slots=2048;
    b.max_pending=128;
    b.error_ratio=1./320;
    b.max_level=20;
    Camera orbit(radius,{1920,1080});
    orbit.set_zoom(17.7);
    Camera street=orbit;
    street.focus(Frame{{1,1,1}});
    street.set_zoom(.25);
    auto time_to_detail=[&](bool prefetch,bool at_orbit) {
        Tiles map(b);
        std::vector<U64> storage(b.slots,UINT64_MAX);
        for (U32 i=0;i<6;++i) storage[i]=Cell{static_cast<Face>(i),0,0,0}.key();
        auto update=[&](const Camera& c,const Camera* forecast) {
            auto jobs=map.plan(c,32,forecast);
            bool future=false;
            for (auto ticket:jobs) {
                if (!map.urgent(ticket)) future=true;
                else CHECK(!future);
                auto slot=map.complete(ticket);
                CHECK(slot && !map.wanted(ticket) && !map.urgent(ticket));
                storage[*slot]=ticket.cell.key();
            }
            CHECK(jobs.size()<=32 && map.stats().resident<=b.slots);
            CHECK(coverage(c,map,storage));
        };
        if (at_orbit) {
            for (int i=0;i<80;++i) update(orbit,prefetch?&street:nullptr);
            CHECK(!map.stats().fallbacks);
        }
        for (U32 i=1;i<=90;++i) {
            update(street,prefetch?&street:nullptr);
            if (!map.stats().fallbacks) {
                CHECK(!map.stats().budget_limited);
                if (prefetch) CHECK(map.stats().speculative && map.stats().forecast_hits);
                return i;
            }
        }
        CHECK(false);
        return 0u;
    };
    const auto cold=time_to_detail(false,false);
    const auto deep=time_to_detail(true,false);
    const auto prepared=time_to_detail(true,true);
    CHECK(deep<cold && prepared==1);
    std::printf("street frames to detail: cold=%u deep=%u predicted=%u\n",cold,deep,prepared);
    {
        Tiles single(b),several(b);
        for (unsigned i=0;i<80;++i) {
            const auto a=single.plan(orbit,40,&street);
            const auto c=several.plan_path(orbit,40,std::array{street,street,street});
            CHECK(std::ranges::equal(a,c));
            CHECK(single.stats().pinned==several.stats().pinned);
            for (auto r:a) CHECK(single.complete(r)==several.complete(r));
        }
        CHECK(several.stats().requested==single.stats().requested);
        CHECK(several.stats().speculative==single.stats().speculative);
        CHECK(std::ranges::equal(single.plan(street,40),several.plan_path(street,40,{})));
    }
    Tiles map(b);
    auto requests=map.plan(orbit,100,&street);
    std::vector<TileRequest> background;
    for (auto job:requests) {
        if (map.urgent(job)) CHECK(map.complete(job));
        else background.push_back(job);
    }
    CHECK(!background.empty() && background.size()<=b.max_pending/2);
    map.plan(street,8);
    CHECK(map.stats().promotions>0);
    const auto obsolete=background.back();
    map.invalidate(obsolete.cell);
    CHECK(!map.wanted(obsolete) && !map.complete(obsolete));
}
void transition() {
    TileBudget b;
    b.slots=2048;
    b.max_pending=128;
    b.max_level=20;
    b.error_ratio=1./320;
    b.buffered_prefetch=true;
    b.blend_px=.3;
    Camera c(radius,{1280,720},{},Frame{{1.,1.,.9999}});
    Tiles map(b);
    std::vector<U64> storage(b.slots,UINT64_MAX);
    for (U32 i=0;i<6;++i) storage[i]=Cell{static_cast<Face>(i),0,0,0}.key();
    auto sample=[&](double error) {
        // Choose the lens so that the level 13 parent has this exact error.
        c.set_zoom(std::log2(2*radius*720*b.error_ratio/(c.lens().base_span*8192*error)));
        for (int n=0;n<80;++n) {
            auto batch=map.plan_path(c,96,std::array{c,c});
            CHECK(batch.size()<=96 && map.stats().pending<=128 && map.stats().pinned<=b.slots);
            for (auto r:batch) {
                auto slot=map.complete(r);
                CHECK(slot);
                storage[*slot]=r.cell.key();
            }
            if (!map.stats().fallbacks && batch.empty()) break;
        }
        CHECK(!map.stats().fallbacks && coverage(c,map,storage));
        const bool blending=error>1.2 && error<1.5;
        CHECK(map.stats().blending==(blending?map.visible().size():0));
        double x=std::clamp((1.5-error)/.3,0.,1.);
        for (auto ref:map.visible()) {
            if (error<=1.2) CHECK(ref.cell.level==13 && !ref.parent_weight);
            else CHECK(ref.cell.level==14 && std::abs(ref.parent_weight-x*x*(3-2*x))<1e-10);
        }
    };
    for (auto e:{1.19,1.21,1.3,1.35,1.49,1.51,1.49,1.35,1.3,1.21,1.19}) sample(e);
    b.blend_px=.8;
    THROWS_AS(std::invalid_argument,Tiles{b});
    b.blend_px=-1;
    THROWS_AS(std::invalid_argument,Tiles{b});
}
void changes() {
    const Cell a{Face::py,4,5,6},b{Face::nx,2,1,3},z{Face::nz,28,268435455,268435455};
    auto children=a.children();
    std::array cells{b,z,a,children[3],b,z,children[1]};
    TileChanges edited(cells);
    CHECK(edited.ranges()==3 && edited.intersects(z.parent()) && edited.intersects(z));
    CHECK(!edited.intersects({Face::nz,28,z.x-1,z.y}));
    CHECK(!edited.intersects({Face::px,0,0,0}));
    CHECK(!TileChanges{}.intersects(a));
    CHECK(TileChanges(children).ranges()==1);
    for (unsigned f=0;f<6;++f) for (unsigned l=0;l<=6;++l) {
        for (U32 y=0;y<(1u<<l);++y) for (U32 x=0;x<(1u<<l);++x) {
            const Cell c{static_cast<Face>(f),static_cast<std::uint8_t>(l),x,y};
            bool wanted=false;
            for (auto other:cells) {
                auto q=c;
                while (q.level>other.level) q=q.parent();
                while (other.level>q.level) other=other.parent();
                if (q==other) wanted=true;
            }
            CHECK(edited.intersects(c)==wanted);
        }
    }
    auto broken=cells;
    broken.back().level=31;
    THROWS_AS(std::invalid_argument,TileChanges(broken));
    THROWS_AS(std::invalid_argument,edited.intersects(broken.back()));
    Tiles planner;
    Camera camera(6'371'000.,{1280,720});
    auto jobs=planner.plan(camera,64);
    CHECK(!jobs.empty());
    auto first=jobs.front();
    const auto scope=first.cell.children();
    planner.invalidate(TileChanges(scope));
    CHECK(!planner.wanted(first) && !planner.complete(first));
    for (auto next:jobs) if (next.cell!=first.cell) CHECK(planner.wanted(next));
}

void partial() {
    Camera view(radius,{1920,1080});
    view.set_zoom(0.);
    TileBudget budget;
    budget.slots=10;
    budget.max_level=1;
    budget.progressive=true;
    budget.blend_px=.15;
    Tiles map(budget);
    std::array<U64,10> storage{};
    for (U32 i=0;i<6;++i) storage[i]=Cell{static_cast<Face>(i),0,0,0}.key();
    auto jobs=map.plan(view,4);
    CHECK(jobs.size()==4);
    const std::vector<TileRequest> pending(jobs.begin(),jobs.end());
    for (unsigned i:{3u,1u}) {
        const auto slot=map.complete(pending[i]);
        CHECK(slot);
        storage[*slot]=pending[i].cell.key();
    }
    CHECK(map.plan(view,4).empty());
    auto result=map.stats();
    CHECK(result.draws==4 && result.inherited==2 && result.pending==2);
    CHECK(coverage(view,map,storage)==187);
    for (auto r:map.visible()) {
        CHECK(r.cell.level==1 && r.cell.face==Face::pz);
        CHECK(r.inherited==(r.cell==pending[0].cell || r.cell==pending[2].cell));
        CHECK(r.slot<10 && (!r.inherited || r.slot==static_cast<U32>(Face::pz)));
    }
    THROWS_AS(std::runtime_error,map.complete(pending[0],[](U32){throw std::runtime_error("drop");}));
    CHECK(!map.wanted(pending[0]));
    auto retry=map.plan(view,1);
    CHECK(retry.size()==1 && retry[0].cell==pending[0].cell && retry[0].token!=pending[0].token);
    for (auto ticket:{retry[0],pending[2]}) {
        const auto slot=map.complete(ticket);
        CHECK(slot);
        storage[*slot]=ticket.cell.key();
    }
    CHECK(map.plan(view,4).empty());
    CHECK(map.stats().inherited==0 && !map.stats().fallbacks);
    CHECK(coverage(view,map,storage)==187);
}

int main() {
    partial();
    stressed(25,400,true,true);
    stressed(2048,1200,true,true);
    stressed(500,300,false,true);
    changes();
    transition();
    prediction();
    stressed(55,340,true);
    stressed(1024,700,true);
    fixed_coverage();
    face_intervals();
    THROWS_AS(std::invalid_argument, Tiles(TileBudget{5}));
    stressed(6,80);
    stressed(50,480);
    stressed(1024,1200);
    refine();
}
