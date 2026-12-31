#pragma once
#include "scenario.hpp"

namespace lab {
// Short-lived per-boundary inputs for the independent display check.
// Producers own disjoint arrays and never inspect one another's clocks.
// Only the joined owner can reduce them in canonical order.
struct WindowReceipts {
    struct City {
        U64 outward,delivered,home,load,goods;
        bool returns;
    };
    std::vector<City> cities;
    std::vector<U64> regions,work;
    std::vector<daily::LocalReceipt> towns;
    Tick begin{};
    std::size_t pitch{};
    U32 count{};

    void reset(const Scenario& state,Tick first,Tick limit) {
        require(limit && state.settlements && state.workshops && state.districts &&
                state.freight.size()==state.cities.size(),"incomplete observed world");
        begin=first;
        pitch=static_cast<std::size_t>(limit);
        count=static_cast<U32>(state.cities.size());
        cities.resize(count*pitch);
        regions.resize(pitch);
        work.resize(pitch);
        towns.resize(pitch);
    }
    void collect(const Scenario& s,U32 i,Tick t) {
        const auto& c=s.cities[i];
        const auto& f=s.freight[i];
        const auto load=c.transport.counts();
        auto& out=cities.at(i*pitch+static_cast<std::size_t>(t-begin));
        out={c.digest+c.hops,c.wait_total+c.delivered,0,(U64{load.queued}<<32)+load.moving,
             f.checksum+mix64(f.received),!!c.back};
        if (c.back) out.home=c.back->digest+mix64(c.back->wait+c.back->hops)+c.back->sent+c.back->arrived;
    }
    U64 digest(std::size_t offset) const {
        require(offset<pitch,"invalid display receipt");
        U64 key=begin+offset+1;
        for (U32 i=0;i<count;++i) {
            const auto& entry=cities[i*pitch+offset];
            key=mix64(key+entry.outward);
            key=mix64(key+entry.delivered);
            if (entry.returns) key=mix64(key+entry.home);
            key=mix64(key+entry.load);
        }
        for (U32 i=0;i<count;++i) key=mix64(key+cities[i*pitch+offset].goods);
        key=mix64(key+regions[offset]);
        key=mix64(key+work[offset]);
        const auto& [r,load]=towns[offset];
        key=mix64(key+mix64(r.digest)+r.wait+mix64(r.hops)+r.changes);
        return mix64(key+mix64(r.sent)+r.arrived+(U64{load.queued}<<32)+load.moving);
    }
};
} // namespace lab
