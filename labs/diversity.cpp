#include "crossing.hpp"
#include <optional>

namespace {
using namespace lab;
constexpr std::array<RouteProfile,4> profiles{{{1,1},{1,2},{1,3},{2,4}}};

std::vector<Link> network(unsigned mix) {
    auto links=Crossing::layout();
    if (!mix) return links;
    // Restrict a subset of horizontal side streets in both directions.
    // All vertical streets and all even rows remain open to every class.
    for (unsigned i=6;i<links.size();i+=2) {
        const auto& e=links[i];
        const auto x=e.from%64,y=e.from/64;
        if (e.to!=e.from+1 || !(y&1) || x>=26 || (x+2*y)%4) continue;
        auto rule=e.passage;
        switch ((x/4+y)%4) {
        case 0: rule.capacity=1; break;
        case 1: rule.capacity=2; break;
        case 2: rule.access=1; break;
        case 3: rule.access=2; break;
        }
        links[i].passage=links[i+1].passage=rule;
    }
    return links;
}
} // namespace

int main(int argc, char** argv) try {
    using namespace lab;
    const unsigned sinks = argc > 1 ? number(argv[1],1,1200) : 128;
    const unsigned capacity = argc > 2 ? number(argv[2],1,2048) : 32;
    const unsigned requests = argc > 3 ? number(argv[3],1,40'000) : 400;
    const unsigned window = argc > 4 ? number(argv[4],1,6000) : 6000;
    const auto mode = argc > 5 ? number(argv[5],0,2) : 0;
    const auto mix = argc > 6 ? number(argv[6],0,2) : 0;
    const bool verify = argc>7 && number(argv[7],0,1);
    Transit sim(Crossing::nodes,network(mix),capacity);
    std::optional<Transit> baseline;
    if (verify) baseline.emplace(Crossing::nodes,network(mix),sinks*5);
    std::vector<Admission> admissions,reference;
    std::vector<Journey> actual_trips,reference_trips;
    if (mode) {
        Stopwatch build;
        const std::array<LinkId,2> hot{0,1};
        auto frequent=mode==2?std::span<const LinkId>(hot):std::span<const LinkId>{};
        require(mix?sim.prepare_profiles(profiles,frequent):sim.prepare_routes(UINT32_MAX,frequent),
                "index unavailable");
        std::cout << "prepare_ms=" << build.ms() << '\n';
    }
    Samples ticks;
    unsigned sent = 0, delivered = 0;
    std::uint64_t digest=0,load=0,entries=0,wait=0,checks=0;
    Samples early;
    std::array<unsigned,4> classes{};
    std::cout << "diversity sinks=" << sinks << " cache_limit=" << capacity
              << " requests=" << requests << " window=" << window << " seed=42"
              << " mode="<<mode<<" mix="<<mix<<" compare="<<verify<<std::endl;
    for (unsigned tick = 0; tick < window && delivered != requests; ++tick) {
        auto prior=sent;
        Stopwatch timer;
        if (tick == 100) {
            sim.change(0, {4,0});
            sim.change(1, {4,0});
        }
        auto request=[&](unsigned id) {
            const auto x = draw(42,id,21,0);
            const auto src = Crossing::at(static_cast<unsigned>(x % 31),
                static_cast<unsigned>((x >> 8) % 48));
            const auto index = static_cast<unsigned>((x >> 24) % sinks);
            const auto dest = Crossing::at(63 - index/48, (index*13) % 48);
            if (!mix) return Request{id,src,dest};
            const auto k=mix==1?index%4:static_cast<unsigned>((x>>55)%4);
            return Request{id,src,dest,profiles[k].access,0,(k==2 && (x>>58)%4==0)?4u:k+1};
        };
        for (unsigned j=0;j<200 && sent<requests;++j,++sent) {
            auto r=request(sent);
            require(sim.submit(r),"submit");
            ++classes[r.units-1];
            load+=r.units;
        }
        auto arrivals=sim.step(UINT32_MAX,verify?&admissions:nullptr);
        for (auto& a : arrivals) {
            entries+=a.hops;
            wait+=a.waited;
            ++delivered;
            digest = mix64(digest + draw(42,a.id,a.finish,a.waited));
        }
        require(sim.counts().total() + delivered == sent, "conservation");
        const double elapsed = timer.ms();
        if (tick == 100) std::cout << "closure_ms=" << elapsed << '\n';
        ticks.add(elapsed);
        if (tick<250) early.add(elapsed);
        if (baseline) {
            if (tick==100) for (LinkId i:{0,1}) baseline->change(i,{4,0});
            for (auto i=prior;i<sent;++i) require(baseline->submit(request(i)),"reference submit");
            auto expected=baseline->step(UINT32_MAX,&reference);
            require(std::ranges::equal(expected,arrivals),"arrival mismatch");
            require(admissions==reference,"hop mismatch");
            checks+=reference.size();
            if (tick%127==0 || tick==100 || tick+1==window || delivered==requests) {
                sim.copy_journeys(actual_trips);
                baseline->copy_journeys(reference_trips);
                require(actual_trips==reference_trips,"active record mismatch");
            }
        }
    }
    ticks.print("diversity_ticks");
    early.print("first_250");
    if (baseline) {
        const auto ref=baseline->network().stats();
        require(!ref.shortcut_queries && !ref.evictions,"reference was not pure reverse trees");
        std::cout<<"reference_trees="<<ref.builds<<" equal_admissions="<<checks
                 <<" equal_arrivals="<<delivered<<" records_equal=1\n";
        if (delivered==requests) require(checks==entries,"hop count mismatch");
    }
    std::cout<<"load="<<load<<" units_1_to_4="<<classes[0]<<','<<classes[1]<<','
             <<classes[2]<<','<<classes[3]<<" completed_hops="<<entries<<" wait="<<wait<<'\n';
    auto s = sim.network().stats();
    std::cout << "sent=" << sent << " delivered=" << delivered << " hits=" << s.hits
              << " builds=" << s.builds << " evictions=" << s.evictions
              << " expanded=" << s.expanded_nodes << " arcs=" << s.shortcut_arcs
              << " triangles=" << s.triangles << " customizations=" << s.customizations
              << " overlay_refreshes=" << s.overlay_refreshes << " indexed_queries=" << s.shortcut_queries << " labels=" << s.label_updates
              << " profile_evictions=" << s.profile_evictions << " indexed_profiles="<<s.indexed_profiles
              << " compact="<<s.compact_profiles<<" local="<<s.local_profiles<<" label_capacity="<<s.label_capacity<<" equivalent="<<s.equivalent_queries
              << " digest=" << digest << '\n';
    memory();
    if (window == 6000) require(delivered == requests, "not drained");
    std::cout<<"result=PASS\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
