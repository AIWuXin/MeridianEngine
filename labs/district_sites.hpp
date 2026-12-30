#pragma once
#include "metrics.hpp"
#include "terrain.hpp"
#include <meridian/time.hpp>
#include <numbers>
#include <unordered_set>

namespace lab {
// Sole origin of district ids for both the renderer and headless traffic.
// 0 and 1 are the authored crossing and harbor. Other ids are port + 2.
struct DistrictSites {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    using Vec=meridian::planet::Vec;
    static constexpr U32 capacity=30'000;
    struct Port { Vec anchor; double size; };
    std::vector<Port> ports;
    U32 remote_begin{},primary_sites{};
    std::vector<Vec> centers;
    DistrictSites() {
        using namespace meridian;
        using namespace meridian::planet;
        constexpr auto tau=2*std::numbers::pi;
        Frame shore;
        Vec landing{0,0,1};
        ports.reserve(capacity-2);
        for (unsigned ring = 0; ring < 12; ++ring) {
            const auto radius = 2200*std::exp2(ring);
            for (unsigned i = 0; i < 210; ++i) {
                auto key = draw(72,ring,i,1);
                const auto a = tau*(key&0xffff)/65536.;
                const double d = radius*(.54+.46*((key>>20)&0xffff)/65535.);
                auto v = shore.surface({std::cos(a)*d,std::sin(a)*d},terrain::radius);
                if (terrain::sample(v) < 7 || terrain::sample(v)>9) continue;
                bool dense = false;
                for (const auto& other : ports)
                    if (length(v-other.anchor)*terrain::radius < radius*.14) {dense = true;break;}
                if (!dense) ports.push_back({v,radius});
            }
        }
        remote_begin=static_cast<U32>(ports.size());
        // Sample the entire sphere at equal area per candidate, not just
        // the neighborhood of the two authored stress fixtures.
        constexpr U32 samples=8192;
        for (U32 i=0;i<samples;++i) {
            const auto y=1-2*(i+.5)/samples;
            const auto phi=i*2.399963229728653;
            const auto q=std::sqrt(1-y*y);
            Vec at{q*std::cos(phi),y,q*std::sin(phi)};
            auto material=terrain::sample(at);
            if (material<8 || material>10 ||
                length(at-terrain::crossing_frame.center())<.012 || length(at-landing)<.009) continue;
            auto key=draw(76,i,2,4);
            const auto importance=key%97==0 ? 2'550'000. : 145'000.+(key>>7)%370000;
            ports.push_back({at,importance});
        }
        primary_sites=static_cast<U32>(ports.size());
        const auto initial=static_cast<U32>(ports.size());
        require(initial>remote_begin && initial<capacity-2,"invalid primary centers");
        std::unordered_set<U64> occupied;
        occupied.reserve(capacity*2);
        for (auto& p:ports) occupied.insert(Cell::locate(p.anchor,13).key());
        // Build settlement clusters near existing land centers rather than
        // populating every cell of the planet. Use a stable insertion order.
        const U32 group=initial-remote_begin;
        for (U32 i=0;i<capacity*24 && ports.size()<capacity-2;++i) {
            const auto source=remote_begin+(i%group);
            const auto h=meridian::draw(198338,source,i/group,2);
            const auto theta=2*std::numbers::pi*(h&65535)/65536.;
            const double distance=4200.+((h>>16)%39000);
            auto center=ports[source].anchor;
            auto p=planet::Frame(center).surface({std::cos(theta)*distance,
                std::sin(theta)*distance},terrain::radius);
            const auto type=terrain::sample(p);
            if (type<8 || type>11 ||
                length(p-terrain::crossing_frame.center())<.006 ||
                length(p-Vec{0,0,1})<.003) continue;
            const auto cell=Cell::locate(p,13);
            if (occupied.contains(cell.key())) continue;
            bool crowded=false;
            for (auto edge:{planet::Side::west,planet::Side::east,planet::Side::north,planet::Side::south})
                if (occupied.contains(cell.adjacent(edge).key())) {crowded=true;break;}
            if (crowded) continue;
            occupied.insert(cell.key());
            ports.push_back({p,0.});
        }
        require(ports.size()==capacity-2,"insufficient sites");
        centers.reserve(capacity);
        centers.push_back(terrain::crossing_frame.center());
        centers.push_back(landing);
        for (auto& p:ports) centers.push_back(p.anchor);
    }
};
inline const DistrictSites& district_sites() {
    static const DistrictSites sites;
    return sites;
}
} // namespace lab
