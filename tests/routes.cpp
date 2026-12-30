#include "route_oracle.hpp"
#include <random>

void sparse_and_parallel() {
    Routes empty(11,{});
    compare(empty,1,11);
    CHECK(empty.incoming().at(0).empty() && empty.outgoing().at(10).empty());
    THROWS_AS(std::out_of_range,empty.incoming().at(11));
    THROWS_AS(std::out_of_range,empty.outgoing().at(UINT32_MAX));
    // Empty first/last rows, a self-loop, and parallel directed edges in
    // deliberately interleaved order. All edge IDs remain the input IDs.
    Routes local(9,{{3,1,{2}}, {2,2,{}}, {6,7,{2}}, {1,2,{2}},
        {6,3,{}}, {7,2,{2}}, {3,1,{2}}, {3,4,{}}, {4,2,{3}}});
    compare(local,1,9);
    const auto rows=local.incoming();
    const auto outgoing=local.outgoing();
    CHECK(rows.nodes()==9 && outgoing.nodes()==9);
    CHECK(std::ranges::equal(rows.at(2),std::array{1u,3u,5u,8u}));
    CHECK(std::ranges::equal(outgoing.at(3),std::array{0u,6u,7u}));
    CHECK(local.first_link(3,2)==0);
    local.change(0,{2,0});
    CHECK(local.first_link(3,2)==6);
    compare(local,1,9);
    local.change(6,{2,0});
    CHECK(local.first_link(3,2)==7);
    compare(local,1,9);
    local.change(0,{2});
    compare(local,1,9);
    auto relocated=std::move(local);
    CHECK(std::ranges::equal(rows.at(1),std::array{0u,6u}));
    CHECK(outgoing.at(3).data()==relocated.outgoing().at(3).data());
    THROWS_AS(std::out_of_range,Routes(1,{{1,0,{}}}));
    THROWS_AS(std::out_of_range,Routes(1,{{0,1,{}}}));
}

int main() {
    sparse_and_parallel();
    Routes g(6, {{0,1,{}}, {0,2,{}}, {2,3,{}}, {1,3,{}}, {4,3,{}}}, 2);
    CHECK(g.next(0, 3) == Hop{0, 2});
    CHECK(g.next(4, 3) == Hop{4, 1});
    CHECK(!g.next(5, 3).reachable());
    g.change(0, {1,0});
    CHECK(g.next(0, 3) == Hop{1, 2});
    CHECK(g.stats().invalidated_nodes == 1);
    g.change(0, {});
    CHECK(g.next(0, 3) == Hop{0, 2});
    CHECK(g.next(0, 1) == Hop{0, 1});
    CHECK(g.next(0, 2) == Hop{1, 1});
    CHECK(g.stats().evictions == 1);
    THROWS_AS(std::invalid_argument, g.change(1, {0,1}));
    THROWS_AS(std::invalid_argument, g.change(1, {UINT32_MAX,1,1,1}));
    THROWS_AS(std::out_of_range, g.next(0, 6));
    Routes huge(3, {{0,1,{UINT32_MAX}}, {1,2,{UINT32_MAX}}});
    CHECK(huge.next(0,2).cost == 2ULL * UINT32_MAX);
    Routes large_cost(3,{{0,1,{32767}}, {1,2,{32767}}, {2,0,{1}}});
    CHECK(large_cost.prepare_shortcuts(1));
    CHECK(large_cost.stats().compact_profiles==1);
    CHECK(large_cost.next(0,2,1)==Hop{0,65534});
    compare(large_cost,1,3);
    for (U32 i=0;i<3;++i) {
        large_cost.change(0,{UINT32_MAX});
        large_cost.change(1,{UINT32_MAX});
        CHECK(large_cost.next(0,2,1)==Hop{0,2ULL*UINT32_MAX});
        CHECK(large_cost.stats().compact_profiles==0);
        compare(large_cost,1,3);
        large_cost.change(0,{1,1,1,32766});
        large_cost.change(1,{32767});
        compare(large_cost,1,3);
        CHECK(large_cost.stats().compact_profiles==1);
    }
    // Three local edge bits leave twelve bits for finite distances up to 4094.
    Routes local(3,{{0,1,{2047}}, {1,2,{2047}}, {2,0,{1}}});
    CHECK(local.prepare_shortcuts(1) && local.stats().local_profiles==1);
    CHECK(local.next(0,2,1)==Hop{0,4094});
    local.change(1,{2048});
    compare(local,1,3);
    CHECK(!local.stats().local_profiles && local.stats().compact_profiles);
    local.change(1,{UINT32_MAX});
    compare(local,1,3);
    CHECK(!local.stats().compact_profiles);
    local.change(1,{2047});
    compare(local,1,3);
    CHECK(local.stats().local_profiles==1);
    for (unsigned degree:{7u,8u}) {
        std::vector<Link> links(degree,{0,1,{5}});
        links.back().passage.ticks=1;
        links.push_back({1,2,{1}});
        links.push_back({2,0,{1}});
        Routes many(3,std::move(links));
        CHECK(many.prepare_shortcuts(1));
        CHECK(many.stats().local_profiles==(degree==7));
        compare(many,1,3);
        CHECK(many.next(0,2,1)==Hop{degree-1,2});
    }
    // Hot links keep 64-bit costs even with compact base labels.
    CHECK(large_cost.prepare_shortcuts(1,std::array<LinkId,1>{0}));
    large_cost.change(0,{UINT32_MAX});
    compare(large_cost,1,3);
    CHECK(large_cost.stats().compact_profiles==1);
    for (unsigned count:{32767u,32768u}) {
        std::vector<Link> many(count,{0,0,{}});
        many.back()={0,1,{4}};
        Routes parallel(2,std::move(many));
        CHECK(parallel.prepare_shortcuts(1));
        CHECK(parallel.stats().compact_profiles==(count==32767));
        CHECK(parallel.next(0,1,1)==Hop{count-1,4});
        CHECK(!parallel.next(1,0,1).reachable());
    }

    // Exercise collisions, in-place repairs and repeated eviction with a
    // one-tree LRU. A stale direct-mapped pointer can alias a new tree.
    for (U32 cap:{1u,2u,4u}) {
        std::vector<Link> star;
        for (unsigned dest=1;dest<36;++dest) star.push_back({0,dest,{dest}});
        Routes tiny(36,std::move(star),cap);
        for (unsigned pass=0;pass<3000;++pass) {
            const unsigned target=1+(pass*17)%35;
            const unsigned mask=1u<<(pass%25);
            tiny.change(target-1,{pass+1});
            CHECK(tiny.next(0,target,mask)==Hop{target-1,pass+1});
            tiny.change(target-1,{1,0});
            CHECK(!tiny.next(0,target,mask).reachable());
        }
        CHECK(tiny.stats().evictions==3000-cap);
    }

    // Exhaust every endpoint combination with trimmed first/last edges.
    // Include parallel links, inaccessible exits, an isolated pair, a
    // singleton, an overlay-only leaf, and an overlay incident to a hub.
    for (U32 variant=0;variant<3;++variant) {
        std::vector<Link> links{{0,1,{7}},{1,0,{1}},{2,1,{}},{1,2,{}},
            {1,3,{3}},{3,1,{2}},{3,4,{1}},{4,3,{1}},{1,4,{4}},{4,1,{}},
            {4,5,{1}},{5,4,{4}},{5,4,{4}},{4,5,{2}},{6,7,{1}},{7,6,{}},
            {8,8,{1}},{3,9,{UINT32_MAX}},{9,3,{UINT32_MAX}},{0,0,{}}};
        Routes indexed(10,links,2);
        constexpr std::array<LinkId,4> hot{0,3,9,14};
        CHECK(indexed.prepare_shortcuts(1,std::span{hot}.first(variant*2)));
        CHECK(indexed.stats().indexed_nodes<10 && indexed.stats().label_capacity>0);
        for (U32 i=0;i<links.size();++i) {
            indexed.change(i,{UINT32_MAX,1,1});
            compare(indexed,1,10);
            indexed.change(i,{1,0});
            compare(indexed,1,10);
            indexed.change(i,links[i].passage);
            compare(indexed,1,10);
        }
    }
    THROWS_AS(std::invalid_argument,g.next(0,3,1,0));
    {
        Routes bands(4,{{0,1,{1,8,1}},{1,3,{1,8,1}},{0,2,{2,12,3}},{2,3,{2,12,3}}});
        constexpr std::array<RouteProfile,3> profiles{{{1,1},{1,9},{2,2}}};
        CHECK(bands.prepare_profiles(profiles,std::array<LinkId,1>{0}));
        CHECK(bands.stats().indexed_profiles==3);
        CHECK(bands.next(0,3,1,8)==Hop{0,2});
        CHECK(bands.next(0,3,1,12)==Hop{2,4});
        CHECK(bands.next(0,3,2,3)==Hop{2,4});
        CHECK(bands.stats().equivalent_queries==3 && !bands.stats().builds);
        bands.change(0,{1,6,1});
        CHECK(bands.next(0,3,1,8)==Hop{2,4});
        CHECK(bands.next(0,3,1,6)==Hop{0,2});
        bands.change(0,{1,8,1});
        CHECK(bands.next(0,3,1,8)==Hop{0,2});
        bands.change(2,{2,UINT32_MAX,3});
        bands.change(3,{2,UINT32_MAX,3});
        CHECK(bands.next(0,3,1,UINT32_MAX)==Hop{2,4});
        THROWS_AS(std::invalid_argument,bands.prepare_profiles({}));
        THROWS_AS(std::invalid_argument,bands.prepare_profiles(std::array{RouteProfile{1,0}}));
        THROWS_AS(std::invalid_argument,bands.prepare_profiles(std::array{RouteProfile{0,1}}));
        THROWS_AS(std::invalid_argument,bands.prepare_profiles(std::array{profiles[0],profiles[0]}));
        THROWS_AS(std::invalid_argument,bands.prepare_profiles(std::array<RouteProfile,5>{}));
        CHECK(bands.prepare_shortcuts(2) && bands.stats().indexed_profiles==1);
        compare(bands,2,4,12);
    }
    std::mt19937 rnd(1729);
    auto random = [&](U32 ceiling) { return static_cast<U32>(rnd() % ceiling); };
    for (U32 trial = 0; trial < 12; ++trial) {
        const U32 n = 5 + random(10);
        std::vector<Link> links;
        auto passage = [&]() -> Passage {
            return {random(6) + 1, random(4), random(4), random(4)};
        };
        for (U32 i = 0; i < 4 * n; ++i)
            links.push_back({random(n), random(n), passage()});
        Routes graph(n, std::move(links), 3 * n);
        if (trial % 4 != 0) {
            const std::array<LinkId,5> frequent{0,1,2,3,4};
            if (trial>=6) {
                const std::array<RouteProfile,4> profiles{{{1,1},{2,2},{3,1},{3,3}}};
                CHECK(graph.prepare_profiles(profiles,frequent));
            } else if (trial > 4) CHECK(graph.prepare_shortcuts(trial % 4,frequent));
            else CHECK(graph.prepare_shortcuts(trial % 4));
        }
        for (U32 step = 0; step < 90; ++step) {
            graph.change(random(4 * n), passage());
            for (U32 mask : {1u,2u,3u}) {
                compare(graph,mask,n);
                if (step%4==0) { compare(graph,mask,n,2); compare(graph,mask,n,3); }
            }
        }
        if (trial % 4 != 0) CHECK(graph.stats().shortcut_queries > 0);
    }
}
