#pragma once
#include "bands.hpp"
#include "district_sites.hpp"
#include <meridian/apportion.hpp>
#include <algorithm>
#include <numbers>
#include <vector>

namespace lab {
// A repeatable spatial stress case. Land centers and routes never move.
// Nearby centers in one level-5 cell share a capacity class. A local
// perturbation breaks identical allocations without changing their order.
inline DistrictBands basin_bands(DistrictBands bands) {
    using namespace meridian;
    require(bands.places>bands.large && bands.places<=DistrictSites::capacity &&
            bands.large<=16 && bands.share==40 && bands.rows==bands.places*1000 &&
            bands.rows>bands.large*Crossing::roster,"invalid basin profile");
    const auto& sites=district_sites().centers;
    std::vector<ShareLimit> limits;
    limits.reserve(bands.places);
    for (U32 i=0;i<bands.places;++i) {
        if (i<bands.large) {
            limits.push_back({0,Crossing::roster,Crossing::roster});
            continue;
        }
        const auto key=planet::Cell::locate(sites[i],5).key();
        const auto type=draw(0x82b6,key,0,0)%12;
        const U32 scale=type<4?0u:type<7?1u:type<9?3u:type<11?8u:20u;
        const auto yield=64u+static_cast<U32>(draw(0xac7e,key,i,1)%65);
        limits.push_back({scale*yield,100,2500});
    }
    auto result=apportion(bands.rows,limits);
    require(result.accepted(),"infeasible basin population");
    std::vector<U32> offsets;
    offsets.reserve(bands.places+1);
    offsets.push_back(0);
    for (auto size:result.units) offsets.push_back(offsets.back()+size);
    bands.offsets=std::make_shared<const std::vector<U32>>(std::move(offsets));
    require(bands.valid_offsets(),"invalid basin boundaries");
    return bands;
}

// Report the initial distribution outside measured ticks. Empty cells
// mean no district center at this resolution. The second area estimate
// classifies a cell by a single land/water sample at its center.
inline void report_basins(const DistrictBands& bands) {
    using namespace meridian::planet;
    constexpr std::uint8_t level=7;
    constexpr U32 side=1u<<level;
    const auto& sites=district_sites().centers;
    std::vector<bool> present(6*side*side);
    auto index=[](Cell c){return (static_cast<U32>(c.face)*side+c.y)*side+c.x;};
    std::vector<U32> counts;
    U64 checksum=0;
    for (U32 i=0;i<bands.places;++i) {
        present[index(Cell::locate(sites[i],level))]=true;
        const auto count=bands.first(i+1)-bands.first(i);
        if (i>=bands.large) counts.push_back(count);
        checksum=meridian::mix64(checksum+(U64{i}<<32)+count);
    }
    std::sort(counts.begin(),counts.end());
    const auto quantile=[&](U32 percent) {return counts[(counts.size()*percent-1)/100];};
    double total=0,empty=0,land=0,empty_land=0;
    for (U32 f=0;f<6;++f)
        for (U32 y=0;y<side;++y)
            for (U32 x=0;x<side;++x) {
                const Cell c{static_cast<Face>(f),level,x,y};
                const auto area=c.solid_angle();
                const bool dry=terrain::sample(c.sample())>=7;
                total+=area;
                if (dry) land+=area;
                if (!present[index(c)]) {
                    empty+=area;
                    if (dry) empty_land+=area;
                }
            }
    require(std::abs(total-4*std::numbers::pi)<1e-9 && land>0,"invalid coverage sample");
    std::cout<<"initial_ordinary="<<counts.size()<<" first_min="<<counts.front()
        <<" first_p25="<<quantile(25)<<" first_p50="<<quantile(50)
        <<" first_p75="<<quantile(75)<<" first_p90="<<quantile(90)<<" first_max="<<counts.back()
        <<" at_floor="<<std::count(counts.begin(),counts.end(),100u)
        <<" at_cap="<<std::count(counts.begin(),counts.end(),2500u)
        <<" initial_layout="<<checksum<<'\n'
        <<"coverage_level="<<static_cast<unsigned>(level)<<" cells="<<present.size()
        <<" empty_cells="<<std::count(present.begin(),present.end(),false)
        <<" empty_area_pct="<<empty*100/total<<" empty_land_sample_pct="<<empty_land*100/land<<'\n';
}
} // namespace lab
