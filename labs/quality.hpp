#pragma once
#include "metrics.hpp"
#include <meridian/stream.hpp>
#include <algorithm>
#include <vector>

namespace lab {
// Sample the covering texture, not its optimistic target. A coarse sibling
// outside the viewport should not count as a blurry visible sample.
struct GroundQuality {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    struct Bin {
        U64 frames{},checked{},soft{},severe{},center{},inherited{},old{},affected{};
        double worst{},focus{};
        void report(const char* label) const {
            std::cout<<"terrain_window="<<label<<" frames="<<frames<<" checked="<<checked
                <<" soft_samples="<<soft<<" hard_samples="<<severe<<" focus_misses="<<center
                <<" inherited_samples="<<inherited<<" stale_samples="<<old<<" affected_frames="<<affected
                <<" worst_sample_px="<<worst<<" worst_focus_px="<<focus<<" holes=0\n";
        }
    } cold,stable;
    struct Page {
        U64 key;
        const meridian::planet::TileRef* ref;
    };
    std::vector<Page> index;
    Samples times;
    void sample(const meridian::planet::Camera& camera,const meridian::planet::TileStream& stream,
                double seconds) {
        using namespace meridian::planet;
        Stopwatch watch;
        auto& totals=seconds<1.?cold:stable;
        ++totals.frames;
        index.clear();
        U32 level=0;
        for (const auto& ref:stream.visible()) {
            index.push_back({ref.cell.key(),&ref});
            level=std::max<U32>(level,ref.cell.level);
        }
        std::sort(index.begin(),index.end(),[](auto a,auto b){return a.key<b.key;});
        auto start=totals.soft;
        for (U32 y=0;y<7;++y) for (U32 x=0;x<13;++x) {
            const auto p=camera.pick({.5+(camera.viewport().width-1.)*x/12,
                                      .5+(camera.viewport().height-1.)*y/6});
            if (!p) continue;
            auto c=Cell::locate(*p,static_cast<std::uint8_t>(level));
            for (;;) {
                auto k=c.key();
                auto found=std::lower_bound(index.begin(),index.end(),k,[](auto a,U64 b){return a.key<b;});
                if (found!=index.end() && found->key==k) {
                    const auto& leaf=*found->ref;
                    const auto error=leaf.error_px;
                    ++totals.checked;
                    totals.worst=std::max(totals.worst,error);
                    totals.soft+=error>1.5;
                    totals.severe+=error>3.;
                    totals.inherited+=leaf.inherited;
                    totals.old+=leaf.stale;
                    if (x==6 && y==3) {
                        totals.focus=std::max(totals.focus,error);
                        totals.center+=error>1.5;
                    }
                    break;
                }
                require(c.level>0,"uncovered ground");
                c=c.parent();
            }
        }
        totals.affected+=totals.soft!=start;
        times.add(watch.ms());
    }
    void report() {
        cold.report("first_second");
        stable.report("after_first_second");
        times.print("ground_check");
    }
};
} // namespace lab
