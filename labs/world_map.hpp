#pragma once
#include "art.hpp"
#include "traffic_frame.hpp"
#include <meridian/surface_totals.hpp>
#include <meridian/tiles.hpp>
#include <numbers>
#include "district_sites.hpp"

// The same district ids feed movement, ownership, surface bins and drawing.
// The small abstract stress profile uses endpoints without a spatial path.
namespace lab {
class WorldMap {
    using Vec=planet::Vec;
    using Cell=planet::Cell;
    using Point=planet::Point;
    using Camera=planet::Camera;
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    std::vector<Vec> locations_;
    std::optional<planet::SurfaceLayout> layout_;
    std::optional<planet::SurfaceTotals> totals_;
    std::vector<Cell> cells_;
    std::vector<U64> previous_;
    std::uint8_t level_=0;
public:
    static constexpr U32 capacity=DistrictSites::capacity;
    bool enabled=true,show_routes=true;
    U32 drawn=0,connections=0;
    bool visible=false;
    void populate() {
        locations_=district_sites().centers;
        layout_.emplace(locations_);
    }
    Vec center(U32 district) const { return locations_.at(district); }
    std::size_t size() const noexcept { return previous_.size(); }
    U64 residents(U32 district) const { return previous_.at(district); }
    U64 settled() const noexcept { return totals_?totals_->total():0; }
    planet::CellTotal group(U32 district) const {
        return totals_?totals_->query(Cell::locate(center(district),level_)):planet::CellTotal{};
    }
    static const regions::Flow* find(const regions::Census& data,U64 id) {
        const auto found=std::lower_bound(data.journeys.begin(),data.journeys.end(),id,
            [](const auto& j,U64 key) { return j.id<key; });
        return found!=data.journeys.end() && found->id==id?&*found:nullptr;
    }
    static double progress(const regions::Census& data,const regions::Flow& f,double within) {
        if (f.stage!=Stage::moving) return 0.;
        return std::clamp((static_cast<double>(data.tick-1-f.entered)+std::clamp(within,0.,1.))/
            static_cast<double>(f.due-f.entered),0.,1.);
    }
    Vec position(const regions::Census& data,const regions::Flow& f,double within) const {
        require(data.geography!=nullptr,"no physical geometry");
        return f.stage==Stage::moving?data.geography->point(f.link,progress(data,f,within)):
            center(f.node);
    }
    // One frame owns its exact totals. Do not cache by tick only: a replay
    // or a replaced world can start with another population at the same tick.
    void update(const TrafficFrame* frame,double zoom) {
        drawn=connections=0;
        visible=false;
        if (!frame || frame->regions.residents.empty()) {
            previous_.clear(); totals_.reset(); return;
        }
        const auto& census=frame->regions;
        const auto& values=census.residents;
        if (values!=previous_) {
            require(values.size()<=locations_.size(),"too many regional figures");
            if (!layout_ || layout_->size()!=values.size())
                layout_.emplace(std::span<const Vec>{locations_}.first(values.size()));
            totals_=layout_->measure(values);
            previous_=values;
        }
        require(totals_ && settled()+census.in_transit==census.population,
            "population changed with field resolution");
        visible=enabled && zoom>5.15;
    }
    template<class Dot>
    void draw(const Camera& camera,const regions::Census& census,
              U32 selected,Dot&& dot) {
        if (!visible) return;
        const auto alpha=terrain::ramp(5.15,6.9,camera.zoom());
        const auto diameter=2.*camera.radius()*camera.pixels_per_metre();
        // Keep a legible marker scale. Blend adjacent visual levels only.
        // Counts and picking always use one canonical level.
        const auto z=std::clamp(std::log2(diameter/std::max(54.,camera.viewport().width/34.)),0.,27.);
        const auto low=static_cast<std::uint8_t>(std::floor(z));
        const auto high=static_cast<std::uint8_t>(low+1);
        const auto blend=terrain::ramp(.22,.78,z-low);
        level_=blend<.5?low:high;
        auto layer=[&](std::uint8_t depth,double strength) {
            if (strength<=0) return;
            const bool primary=depth==level_;
            if (!planet::cover(camera,depth,20.,8192,cells_)) return;
            for (auto cell:cells_) {
                const auto count=totals_->query(cell);
                if (!count.units) continue;
                auto spot=camera.project(center(count.representative));
                if (!spot.visible) continue;
                const auto size=std::clamp(3.+1.24*std::log2(1.+count.units/1000.),3.,14.);
                const auto tint=count.units>75000?9u:count.units>3500?4u:15u;
                dot(spot.pixel,size,tint,alpha*strength,
                    primary?count.representative:UINT32_MAX,primary);
                if (primary) ++drawn;
            }
        };
        layer(low,1.-blend);
        layer(high,blend);
        if (selected<size()) {
            const auto spot=camera.project(center(selected));
            if (spot.visible) dot(spot.pixel,12.,9,alpha,selected,true);
        }
        if (census.geography || !show_routes || camera.zoom()<12.) return;
        // Show links between known endpoints. No vessel is placed along
        // this arc: the simulation uses an abstract 256-node transit graph.
        for (const auto& flow:census.journeys) {
            const auto a=center(flow.from), b=center(flow.to);
            if (selected<size() && selected!=flow.from && selected!=flow.to) continue;
            auto p=camera.project(a),q=camera.project(b);
            if (!p.visible || !q.visible) continue;
            const double arc=planet::angle(a,b);
            if (arc<.0001 || arc>3.) continue;
            const auto dist=std::hypot(p.pixel.x-q.pixel.x,p.pixel.y-q.pixel.y);
            if (dist<20.) continue;
            const auto pieces=std::clamp(static_cast<int>(dist/6),3,240);
            const auto inverse=1./std::sin(arc);
            const auto w=terrain::ramp(12.,13.5,camera.zoom());
            for (int i=1;i<pieces;++i) {
                const auto t=static_cast<double>(i)/pieces;
                auto at=camera.project((a*std::sin(arc*(1-t))+b*std::sin(arc*t))*inverse);
                if (at.visible) dot(at.pixel,2.,5,.84*w,UINT32_MAX,false);
            }
            dot(p.pixel,6.,8,w,flow.from,true);
            dot(q.pixel,7.,9,w,flow.to,true);
            if (++connections>=4) break;
        }
    }
};
} // namespace lab
