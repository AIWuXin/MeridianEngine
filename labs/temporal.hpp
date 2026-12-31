#pragma once
#include "scenario.hpp"
#include <meridian/runtime.hpp>

namespace lab {
// A second, independent mask keeps all historical Methods flags meaningful.
// No option, trace or cached proof belongs to the host archive.
struct Temporal {
    static constexpr U32 pages=1,stream=2,route=4,streets=8,transfers=16,windows=32,split=64,gates=128,cohorts=256,flows=512,lending=1024,arrivals=2048;
    static constexpr U32 queues=4096,packs=8192,converge=16384,early=32768,splice=65536,indexed=131072,directions=262144;
    static constexpr U32 supported=pages|stream|route|streets|transfers|windows|split|gates|cohorts|flows|lending|arrivals|queues|packs|converge|early|splice|indexed|directions;
    U32 flags{},width=1;
    bool enabled(U32 bit) const noexcept {return (flags&bit)!=0;}
    WorkerLending policy() const noexcept {
        if (enabled(early)) return WorkerLending::after_chain;
        return enabled(lending)?WorkerLending::after_partition:WorkerLending::disabled;
    }
    static Temporal parse(int& argc,char** argv) {
        if (argc<4 || std::string_view(argv[argc-3])!="--temporal") return {};
        Temporal result{number(argv[argc-2],0,supported),number(argv[argc-1],1,256)};
        require(!(result.flags&~supported) && ((result.width==1 && !result.enabled(split|lending)) || result.enabled(windows)),"invalid temporal options");
        require(!result.enabled(flows) || result.enabled(split),"city streams require disjoint ownership");
        require(!result.enabled(splice) || result.enabled(converge),"combined groups require a converging frontier");
        argc-=3;
        require(!result.enabled(early) || (result.enabled(split) && result.enabled(lending)),
                "chain lending requires a parallel window and lending");
        return result;
    }
    void apply(Scenario& s) const {
        s.population.contiguous=enabled(pages);
        if (s.workshops) s.workshops->stream_cycles=enabled(stream);
        if (enabled(route) && s.districts) static_cast<void>(s.districts->prepare_hubs());
        if (enabled(streets)) for (auto& city:s.cities) city.prepare_alternative();
        if (s.districts) s.districts->reuse_transfers(enabled(transfers|indexed),enabled(indexed));
        if (s.settlements) s.settlements->active_mask(enabled(gates),enabled(arrivals));
        // Sharing adjacent choices helps clustered origins. The broader
        // frontier map can also find converging trips on a grid.
        for (auto& city:s.cities) {
            city.transport.prefer_shared_decisions(city.back && enabled(cohorts));
            using Packing=Transit::MovePacking;
            auto mode=Packing::disabled;
            if (city.back && enabled(packs)) mode=Packing::departures;
            if (enabled(converge)) mode=enabled(splice)?Packing::combine:Packing::converge;
            city.transport.prefer_packed_moves(mode);
            city.transport.prefer_batched_directions(enabled(directions));
            city.transport.prefer_ordered_queues(!city.back && enabled(queues));
        }
    }
    void report(const Scenario& s) const {
        if (!flags || !s.districts) return;
        const auto rs=s.districts->route_stats();
        if (enabled(indexed)) std::cout<<"indexed_transfers="<<s.districts->indexed_transfers()<<'\n';
        U64 saved=0,releases=0,packed=0,batched=0;
        for (const auto& city:s.cities) {
            saved+=city.transport.shared_decisions();
            releases+=city.transport.ordered_releases();
            packed+=city.transport.packed_moves();
            batched+=city.transport.batched_directions();
        }
        std::cout<<"shared_after_load="<<saved<<" ordered_releases="<<releases<<" packed_moves="<<packed<<" batched_directions="<<batched<<'\n';
        std::cout<<"route_index="<<rs.hub_profiles<<" bytes_used="<<rs.hub_bytes
                 <<" via_hubs="<<rs.hub_queries<<" queries="<<rs.shortcut_queries
                 <<" labels="<<rs.label_updates<<" evictions="<<rs.profile_evictions
                 <<" overlay_updates="<<rs.overlay_refreshes<<" hub_fallback="<<(enabled(route) && !rs.hub_profiles)<<'\n';
    }
    void print() const {
        if (flags || width!=1) std::cout<<"temporal_mask="<<flags<<" max_width="<<width<<'\n';
    }
};
} // namespace lab
