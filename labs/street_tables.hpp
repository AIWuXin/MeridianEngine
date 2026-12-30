#pragma once
#include "streets.hpp"
#include <meridian/directions.hpp>

namespace lab::city {
// Cache two anticipated states of a bottleneck, without changing when an
// edit is applied. The host decides which destinations justify an index.
// An unexpected third state is handled by the ordinary route solver.
struct StreetTables {
    std::vector<DirectionTable> data;
    U64 signature{};
    U32 open_rows{},closed_rows{};
    double open_ms{},closed_ms{};
    StreetTables(const Streets& roads,Executor& pool,bool homes):signature(roads.digest) {
        Routes graph(roads.graph().nodes(),roads.copy());
        std::vector<NodeId> goals;
        for (auto& door:roads.work) goals.push_back(door.node);
        const auto jobs=goals.size();
        if (homes) for (auto& door:roads.homes) goals.push_back(door.node);
        Stopwatch timer;
        data.push_back(DirectionTable::build(graph,goals,pool).value());
        open_ms=timer.ms();
        open_rows=data.back().destinations();
        goals.resize(jobs);
        for (auto id:std::span{roads.bridge}.first(2)) {
            auto pass=graph.links()[id].passage;
            pass.capacity=0;
            graph.change(id,pass);
        }
        timer={};
        data.push_back(DirectionTable::build(graph,goals,pool).value());
        closed_ms=timer.ms();
        closed_rows=data.back().destinations();
    }
    void apply(Transit& t) const {
        require(t.set_directions(data),"street direction endpoints changed");
    }
    // One fixed lab layout can be reused across sessions, saves and
    // counterfactual branches. The engine checks every endpoint and
    // profile cost independently of this cheap cache selector.
    static void attach(const Streets& roads,Transit& t) {
        static const StreetTables cached=[&] {
            Executor workers(4);
            return StreetTables(roads,workers,true);
        }();
        if (roads.digest==cached.signature) cached.apply(t);
    }
    void report() const {
        std::cout<<"table_open_rows="<<open_rows<<" table_closed_rows="<<closed_rows
            <<" table_open_ms="<<open_ms<<" table_closed_ms="<<closed_ms
            <<" table_bytes="<<data[0].payload_bytes()+data[1].payload_bytes()<<std::endl;
    }
};
} // namespace lab::city
