#include "metrics.hpp"
#include "streaming.hpp"
#include <algorithm>
#include <array>
#include <deque>
#include <unordered_map>

namespace {
using namespace meridian::planet;
using namespace lab;
using U32=std::uint32_t;
using U64=std::uint64_t;

struct Path {
    std::vector<Camera> frames;
    Camera current;
    void move(Frame destination,double z,U32 count) {
        Flight flight(current,destination,z);
        for (U32 i=1;i<=count;++i) {
            flight.sample(current,static_cast<double>(i)/count);
            frames.push_back(current);
        }
    }
    Path(Viewport viewport,U32 variant):current(6'371'000,viewport) {
        const Frame first;
        const Frame second{{.829,.52,.235}};
        const Frame third{{-.65,.413,-.5}};
        const auto home=IsoGrid{}.zoom_for(current);
        current.set_zoom(home);
        if (variant) {
            // Enter the seam near a three-face corner, turn over both
            // polar regions, and end with a long outbound zoom.
            current.focus(Frame({1.,1.-.08*variant,1.-.003*variant}));
            frames.push_back(current);
            move(Frame({.2*variant,-1.,.001}),-1.67,640+21*variant);
            move(Frame({.23,1.,.012*variant}),2.7,810+11*variant);
            move(Frame({-.3,-.15,-.91}),-1.67,792+17*variant);
            move(first,17.7,484+21*variant);
            return;
        }
        frames.push_back(current);
        move(first,17.7,630);
        move(second,17.7,200);
        move(second,home,540);
        move(second,4.1,180);
        move(second,.2,125);
        move(third,1.3,840);
        move(first,home,840);
    }
};

struct Run {
    struct Pending { TileRequest job; U32 ready; };
    std::deque<Pending> jobs;
    std::vector<U64> slots;
    std::unordered_map<U64,std::uint8_t> visible;
    std::uint8_t max_level;
    U64 borrowed=0,level_cap=0;
    Tiles tiles;
    Samples times,errors;
    U32 fallbacks{}, deficits{}, severe{}, limited{}, peak{}, focus_misses{};
    U64 samples{},soft{},severe_samples{};
    double visible_error{},center_error{};
    bool reversals=false;
    explicit Run(TileBudget settings,bool reverse):slots(settings.slots,UINT64_MAX),max_level(settings.max_level),tiles(settings),reversals(reverse) {
        for (U32 i=0;i<6;++i) slots[i]=Cell{static_cast<Face>(i),0,0,0}.key();
    }
    void verify(const Camera& cam) {
        visible.clear();
        for (auto ref:tiles.visible()) {
            const auto source=ref.source();
            require(slots.at(ref.slot)==source.key() && visible.emplace(ref.cell.key(),source.level).second,
                    "bad tile reference");
            if (ref.parent_weight) require(ref.cell.level && ref.parent_weight>0 &&
                ref.parent_weight<=1 && slots.at(ref.parent_slot)==ref.cell.parent().key(),
                "incorrect blend parent");
        }
        for (U32 y=0;y<7;++y) for (U32 x=0;x<13;++x) {
            auto n=cam.pick({.5+(cam.viewport().width-1.)*x/12,.5+(cam.viewport().height-1.)*y/6});
            if (!n) continue;
            ++samples;
            auto c=Cell::locate(*n,max_level);
            while (!visible.contains(c.key())) {
                require(c.level,"missing terrain");
                c=c.parent();
            }
            if (visible.at(c.key())!=c.level) {
                ++borrowed;
                c=c.parent();
            }
            const auto e=cam.pixels_per_metre()*cam.radius()/(160*(1u<<c.level));
            if (c.level==max_level && e>1.5) ++level_cap;
            if (c.level<max_level) {
                visible_error=std::max(visible_error,e);
                if (x==6 && y==3) center_error=std::max(center_error,e);
            }
            if (e>1.5 && c.level<max_level) {
                severe_samples+=e>3;
                ++soft;
                if (x==6 && y==3) ++focus_misses;
            }
        }
    }
    void run(const std::vector<Camera>& path,U32 ahead,U32 delay,U32 issue,U32 upload,U32 count=1) {
        auto start=path.front();
        std::vector<Camera> future;
        future.reserve(count);
        for (U32 i=0;i<100;++i) {
            for (auto r:tiles.plan(start,128)) {
                auto slot=tiles.complete(r);
                require(slot.has_value(),"warmup");
                slots[*slot]=r.cell.key();
            }
            if (!tiles.stats().fallbacks) break;
        }
        const auto initial=tiles.stats();
        // A reversal is deliberately invisible to the predictor until
        // the next frame. Extrapolate only the current heading.
        struct Pose { U32 index; bool back; };
        std::vector<Pose> poses;
        for (U32 i=0;i<path.size();++i) {
            poses.push_back({i,false});
            if (reversals && i%157==156) {
                for (U32 j=1;j<=64;++j) poses.push_back({i-j,true});
                for (U32 j=1;j<=64;++j) poses.push_back({i-64+j,false});
            }
        }
        for (U32 i=0;i<poses.size();++i) {
            const auto [index,back]=poses[i];
            const auto& c=path[index];
            future.clear();
            if (ahead) for (U32 j=1;j<=count;++j) {
                auto lead=ahead*j/count;
                auto at=back?index-std::min(index,lead):index+lead;
                future.push_back(path[std::min<std::size_t>(at,path.size()-1)]);
            }
            Stopwatch timer;
            auto requested=tiles.plan_path(c,issue,future);
            std::erase_if(jobs,[&](auto& task){return !tiles.wanted(task.job);});
            for (auto r:requested) jobs.push_back({r,i+delay});
            std::stable_partition(jobs.begin(),jobs.end(),[&](auto j){return tiles.urgent(j.job);});
            U32 done=0;
            for (auto it=jobs.begin();it!=jobs.end() && done<upload;) {
                if (it->ready>i) { ++it;continue; }
                auto slot=tiles.complete(it->job);
                require(slot.has_value(),"lost reserved slot");
                slots[*slot]=it->job.cell.key();
                it=jobs.erase(it);
                ++done;
            }
            times.add(timer.ms());
            const auto s=tiles.stats();
            fallbacks+=s.fallbacks!=0;
            limited+=s.budget_limited!=0;
            peak=std::max(peak,s.pending);
            double e=0;
            for (auto t:tiles.visible()) if (t.source().level<max_level) e=std::max(e,t.error_px);
            errors.add(e);
            deficits+=e>1.5;
            severe+=e>3;
            verify(c);
        }
        const auto s=tiles.stats();
        // No future poses after the camera stops. Enforce the same
        // request, latency and upload bounds while the cache settles.
        U32 drain=0;
        for (;drain<1024;++drain) {
            auto requested=tiles.plan(path.back(),issue);
            const auto stamp=static_cast<U32>(poses.size())+drain;
            std::erase_if(jobs,[&](const auto& j){return !tiles.wanted(j.job);});
            for (auto r:requested) jobs.push_back({r,stamp+delay});
            U32 pushed=0;
            for (auto it=jobs.begin();it!=jobs.end() && pushed<upload;) {
                if (it->ready>stamp) { ++it;continue; }
                auto slot=tiles.complete(it->job);
                require(slot.has_value(),"lost stop request");
                slots[*slot]=it->job.cell.key();
                it=jobs.erase(it);
                ++pushed;
            }
            if (jobs.empty() && !tiles.stats().fallbacks && !tiles.stats().pending) break;
        }
        require(drain<1024 && !tiles.stats().inherited,"stop never converged");
        for (const auto& leaf:tiles.visible()) require(slots.at(leaf.slot)==leaf.cell.key() &&
            (leaf.cell.level==max_level || leaf.error_px<=1.5),"missing final detail");
        std::cout<<"lookahead_frames="<<ahead<<" samples="<<(ahead?count:0)<<" frames="<<poses.size()
                 <<" regular_fallback_frames="<<fallbacks
                 <<" over_split="<<deficits<<" over_twice_split="<<severe
                 <<" focus_misses="<<focus_misses<<" limited="<<limited<<" peak_pending="<<peak
                 <<" loaded="<<s.loaded-initial.loaded<<" predicted="<<s.speculative
                 <<" promoted="<<s.promotions<<" forecast_hits="<<s.forecast_hits
                 <<" canceled="<<s.canceled-initial.canceled<<" checked="<<samples<<" soft_samples="<<soft
                 <<" hard_samples="<<severe_samples<<" worst_sample_px="<<visible_error
                 <<" worst_focus_px="<<center_error<<" worst_nonterminal_px="<<*std::max_element(errors.data.begin(),errors.data.end())
                 <<" inherited_samples="<<borrowed<<" capped_samples="<<level_cap
                 <<" settle_frames="<<drain<<" holes=0\n";
        times.print("planning_and_mock_queue");
    }
};
}
int main(int argc,char** argv) try {
    const auto latency=argc>1?number(argv[1],0,32):3;
    const auto issue=argc>2?number(argv[2],1,128):40;
    const auto upload=argc>3?number(argv[3],1,128):24;
    const bool reversals=argc>4 && number(argv[4],0,1);
    const auto profile=argc>9?number(argv[9],0,3):1u;
    const auto variant=argc>10?number(argv[10],0,10):0u;
    auto config=streaming::budget();
    if (profile<2) {
        config.slots=2048;
        config.max_pending=128;
        config.max_level=20;
        config.progressive=profile!=0;
    }
    config.blend_px=argc>8?number(argv[8],0,75)/100.:.14;
    const Viewport size=profile==3?Viewport{3840,2160}:Viewport{1920,1080};
    Path path(size,variant);
    std::cout<<"synthetic view="<<size.width<<'x'<<size.height<<" hz=60 slots="<<config.slots
             <<" pending_limit="<<config.max_pending<<" issue="<<issue
             <<" profile="<<profile<<" variant="<<variant<<" progressive="<<config.progressive
             <<" max_level="<<static_cast<unsigned>(config.max_level)<<" blend_px="<<config.blend_px<<" reversals="<<reversals<<" latency_frames="<<latency<<" upload_limit="<<upload<<" warmup=first_view\n";
    if (argc>5) {
        const auto count=number(argv[5],1,12);
        const auto first=argc>6?number(argv[6],1,120):24u;
        const auto end=argc>7?number(argv[7],first,120):first;
        for (U32 h=first;h<=end;h+=6)
            Run(config,reversals).run(path.frames,h,latency,issue,upload,count);
        return 0;
    }
    for (auto lead:{0u,6u,12u,24u,36u,51u}) Run(config,reversals).run(path.frames,lead,latency,issue,upload);
    for (auto count:{2u,3u,4u,6u}) Run(config,reversals).run(path.frames,24,latency,issue,upload,count);
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
