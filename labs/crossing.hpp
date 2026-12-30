#pragma once
#include "metrics.hpp"
#include "step_log.hpp"
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <vector>

namespace lab {
using namespace meridian;

// A 64 x 48 directed grid with a cut, three crossing points, and several
// shared sinks. All identifiers belong to this synthetic test fixture.
struct Crossing {
    static constexpr unsigned width = 64, height = 48, nodes = width * height;
    static constexpr unsigned roster = 100'000, requests = 40'000, rush = 200;
    static constexpr Tick close_at = 100;
    static constexpr std::array<unsigned,8> sinks{5,10,16,21,26,31,37,42};
    static constexpr NodeId at(unsigned x, unsigned y) { return y * width + x; }
    static std::vector<Link> layout() {
        std::vector<Link> links;
        auto pair = [&](NodeId a, NodeId b, Passage p) {
            links.push_back({a,b,p});
            links.push_back({b,a,p});
        };
        pair(at(31,24),at(32,24),{4,72});
        pair(at(31,8),at(32,8),{6,80});
        pair(at(31,40),at(32,40),{11,30});
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x) {
                const auto node = at(x,y);
                if (x+1 < width && x != 31) pair(node,node+1,{1,240});
                if (y+1 < height) pair(node,node+width,{1,240});
            }
        return links;
    }

    Transit transport{nodes, layout(), 12};
    std::unique_ptr<Transit> alternative;
    struct Local {
        NodeId home, target;
        Tick start, finish = UINT64_MAX;
        Tick wait = 0;
    };
    std::vector<Local> local;
    // An expanded city still has a single transport, morning attendance
    // and set of accounts. A second trip uses the same journey id only
    // after every outbound receipt has been settled.
    struct ReturnFlow {
        struct Timing {Tick finish=UINT64_MAX,wait{};};
        std::array<LinkId,4> bridges{};
        unsigned capacity{},sent{},arrived{};
        std::uint64_t digest{},wait{},hops{};
        std::vector<Timing> timings=std::vector<Timing>(requests);
    };
    static constexpr Tick return_at=3000,reopen_at=1300;
    std::unique_ptr<ReturnFlow> back;
    LinkId main() const noexcept {return back?back->bridges[0]:0u;}
    bool blocked() const {return !transport.network().links()[main()].passage.capacity;}
    bool returning() const noexcept {return back && transport.now() && (transport.now()-1)%cycle>=return_at;}
    unsigned waiting_for_receipts() const {return sent-delivered;}
    std::uint64_t seed;
    std::uint64_t digest = 0, wait_total = 0, hops = 0;
    unsigned delivered = 0, sent = 0, last_tick = 0, longest = 0;
    std::size_t peak_queue = 0, peak_pending = 0, affected = 0, in_flight_at_close = 0;

    explicit Crossing(std::uint64_t unique) : local(roster), seed(unique) {
        transport.reserve_capacity(requests);
        for (unsigned i = 0; i < roster; ++i) {
            auto x = draw(seed, i, 41, 0);
            local[i].home = at(static_cast<unsigned>(x % 31),
                static_cast<unsigned>((x >> 8) % height));
            local[i].target = at(58, sinks[(x >> 32) % sinks.size()]);
            local[i].start = i < requests ? i / (requests / rush) : UINT64_MAX;
        }
    }

    Crossing(std::uint64_t unique,NodeId size,std::vector<Link> links,std::array<LinkId,4> spans,
             std::vector<Local> addresses)
        :transport(size,std::move(links)),local(std::move(addresses)),
         back(std::make_unique<ReturnFlow>()),seed(unique) {
        require(local.size()==roster,"expanded city has incomplete addresses");
        back->bridges=spans;
        back->capacity=transport.network().links()[main()].passage.capacity;
        transport.reserve_capacity(requests);
        require(transport.prepare_routes(UINT32_MAX,std::span{spans}.first(2)) &&
                transport.prepare_hubs(),"expanded routing budget exceeded");
    }

    // Mode 0 keeps the continuous baseline. Modes 1 and 2 use the same
    // average capacity, with service only twice in each 20-tick period.
    void ferry(unsigned mode) {
        require(!back && mode<=2 && !transport.now(),"invalid service switch");
        alternative.reset();
        for (auto id:{4u,5u}) transport.change(id,{11,mode?300u:30u});
        if (!mode) {transport.set_timetable({});return;}
        transport.set_timetable({{{4,20,{0,8}},{5,20,{0,8}}},
                                  mode==2?ServiceRouting::earliest:ServiceRouting::fixed_cost});
    }
    // A recurring closure can keep both route configurations warm.
    // Occupancy belongs to the running transit and is never duplicated.
    void prepare_alternative() {
        if (back) return; // The hub overlay already covers these edits.
        auto active=transport.network().links();
        std::vector<Link> other(active.begin(),active.end());
        auto capacity=other[0].passage.capacity?0u:72u;
        other[0].passage.capacity=other[1].passage.capacity=capacity;
        auto next=std::make_unique<Transit>(nodes,std::move(other),12);
        next->set_timetable(transport.timetable());
        for (auto y:sinks) {
            const auto target=at(58,y);
            require(next->plan(0,target,0).reachable() && transport.plan(0,target,0).reachable(),
                    "unable to prepare crossing");
        }
        alternative=std::move(next);
    }
    static constexpr Tick cycle = 6000;
    // Each person retains the most recent receipt for each leg. Until
    // today's arrival, that is yesterday's receipt (or absent on day 1).
    // An open network with no queues gives a physical lower bound even
    // when the saved network is closed or previously changed mid-trip.
    static bool receipt(Tick finish,Tick waited,Tick day,Tick phase,Tick start,
                        bool completed,Tick minimum) noexcept {
        if (finish==UINT64_MAX) return !day && !completed && !waited;
        if (finish>=day+phase || finish/cycle+static_cast<Tick>(!completed)!=day/cycle ||
                finish%cycle<start) return false;
        const auto elapsed=finish%cycle-start;
        if (!minimum) return !elapsed && !waited;
        return elapsed>=minimum && waited<=elapsed-minimum;
    }
    void switch_bridge(bool closed) {
        const unsigned capacity=closed?0u:back?back->capacity:72u;
        if (transport.network().links()[main()].passage.capacity==capacity) return;
        if (alternative) {
            require(alternative->network().links()[0].passage.capacity==capacity &&
                    transport.exchange_passages(*alternative),"cannot apply prepared closure");
        } else {
            transport.change(main(),{4,capacity});
            transport.change(back?back->bridges[1]:1u,{4,capacity});
        }
    }
    void edit(bool closed) {
        if (!closed) {
            require(transport.now() % cycle == 0 && delivered == requests,
                "previous rush has not drained");
            sent = delivered = 0;
            if (back) {
                require(back->arrived==requests && !transport.counts().total(),"missing return");
                back->sent=back->arrived=0;
            }
        } else {
            auto& t = transport;
            const auto a=main(),b=back?back->bridges[1]:no_link;
            affected = t.queue_size(a)+(back?t.queue_size(b):0);
            for (unsigned id = 0; id < sent; ++id) {
                const auto* j = t.find(id);
                if (j && j->stage == Stage::moving && (j->link==a || j->link==b)) ++in_flight_at_close;
            }
        }
        switch_bridge(closed);
    }
    void return_step(Tick phase,proof::TrafficLog* log=nullptr) {
        const auto tick=transport.now();
        auto& b=*back;
        require(delivered==requests,"unfinished outbound commute");
        while (b.sent<requests && local[b.sent].start+return_at==phase) {
            auto& r=local[b.sent];
            const Request request{b.sent,r.target,r.home};
            require(transport.submit(request),"rejected homeward trip");
            if (log) log->requests.push_back(request);
            ++b.sent;
        }
        const auto returning_now=transport.step(UINT32_MAX,log?&log->admissions:nullptr);
        if (log) log->arrivals.assign(returning_now.begin(),returning_now.end());
        for (auto& a:returning_now) {
            const auto id=static_cast<unsigned>(a.id);
            auto& data=b.timings.at(id);
            require(a.id<b.sent && a.start%cycle==local[id].start+return_at && a.finish==tick &&
                    tick-a.start>=a.waited+a.hops && (data.finish==UINT64_MAX || data.finish<tick-phase),
                    "invalid homeward receipt");
            data={tick,a.waited};
            ++b.arrived;
            b.hops+=a.hops;
            b.wait+=a.waited;
            b.digest=mix64(b.digest+draw(seed,id,a.waited,tick));
        }
        auto counts=transport.counts();
        require(!counts.blocked && !counts.pending && counts.total()+b.arrived==b.sent,"lost return");
        peak_queue=std::max(peak_queue,counts.queued);
    }
    std::span<const Arrival> step(bool closure, std::uint32_t budget = UINT32_MAX,
                                  std::vector<Admission>* report=nullptr,
                                  std::span<const std::uint8_t> filter={},
                                  proof::TrafficLog* log=nullptr) {
        if (log) {
            require(!report && filter.empty(),"conflicting traffic diagnostics");
            log->reset();
            report=&log->admissions;
        }
        auto& t = transport;
        const Tick tick = t.now();
        if (closure && tick == close_at) edit(true);
        const auto phase = tick % cycle;
        if (back) {
            if (phase==reopen_at) switch_bridge(false);
            if (phase>=return_at) {
                return_step(phase,log);
                return {}; // The afternoon does not mint a second work order.
            }
        }
        while (sent < requests && local[sent].start == phase) {
            const auto& r = local[sent];
            const Request request{sent,r.home,r.target};
            require(t.submit(request), "rejected request");
            if (log) log->requests.push_back(request);
            ++sent;
        }
        auto results = t.step(budget,report,filter);
        if (log) log->arrivals.assign(results.begin(),results.end());
        if (blocked()) {
            require(t.queue_size(main())==0 && t.queue_size(back?back->bridges[1]:1u)==0,
                "queue on closed link");
        }
        for (const auto& a : results) {
            auto& r = local.at(static_cast<std::size_t>(a.id));
            require(a.start % cycle == r.start && a.finish == tick &&
                (r.finish == UINT64_MAX || r.finish < tick - phase),
                "missing or repeated completion");
            require(a.finish - a.start >= a.hops + a.waited, "impossible trip");
            r.finish = a.finish;
            r.wait = a.waited;
            ++delivered;
            longest = std::max(longest, static_cast<unsigned>(a.finish - a.start));
            last_tick = static_cast<unsigned>(tick);
            digest = mix64(digest + draw(seed,a.id,a.waited,a.finish));
            wait_total += a.waited;
            hops += a.hops;
        }
        const auto counts = t.counts();
        require(!counts.blocked && counts.total() + delivered == sent, "trip conservation");
        peak_queue = std::max(peak_queue, counts.queued);
        peak_pending = std::max(peak_pending, counts.pending);
        return results;
    }
    void report() const {
        auto stats = transport.network().stats();
        std::cout << "crossing seed=" << seed << " records=" << roster
            << " nodes=" << transport.network().nodes() << " links=" << transport.network().links().size()
            << " sent=" << sent << " delivered=" << delivered << " hops=" << hops
            << " last_tick=" << last_tick << " longest=" << longest
            << " wait_sum=" << wait_total << " peak_queue=" << peak_queue
            << " peak_pending=" << peak_pending << " requeued=" << affected
            << " on_closed_link=" << in_flight_at_close
            << " cache_hits=" << stats.hits << " builds=" << stats.builds
            << " invalidated=" << stats.invalidated_nodes
            << " expanded=" << stats.expanded_nodes << " digest=" << digest << '\n';
    }
};
} // namespace lab
