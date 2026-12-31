#include "check.hpp"
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <map>
#include <random>
#include <tuple>
#include <thread>
#include <utility>

using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U32 nodes=6;

// Slow, independent reference. No traffic queues persist between ticks.
// Each decision solves the graph from scratch with Bellman-Ford. Each
// release sorts all contenders, including all old waiters, in one list.
struct Reference {
    Tick now=0;
    std::vector<Link> edges;
    std::map<TripId,Journey> live;
    std::vector<Admission> admitted;
    std::vector<Arrival> arrived;
    U32 direct=0,backlog=0,bypass_prevented=0,unreachable=0;

    static bool fits(const Request& r,Passage p) {
        return r.units<=p.capacity && (r.access&p.access)!=0;
    }
    LinkId next(const Journey& j) const {
        std::array<U64,nodes> d{};
        d.fill(UINT64_MAX);
        d[j.request.destination]=0;
        for (U32 i=1;i<nodes;++i) {
            const auto last=d;
            for (const auto& e:edges) if (fits(j.request,e.passage) && last[e.to]!=UINT64_MAX)
                d[e.from]=std::min(d[e.from],last[e.to]+e.passage.ticks+e.passage.penalty);
        }
        if (d[j.node]==UINT64_MAX) return no_link;
        for (LinkId i=0;i<edges.size();++i) {
            const auto& e=edges[i];
            if (e.from==j.node && fits(j.request,e.passage) && d[e.to]!=UINT64_MAX &&
                d[e.to]+e.passage.ticks+e.passage.penalty==d[j.node]) return i;
        }
        CHECK(false);
        return no_link;
    }
    void change(LinkId id,Passage p) {
        auto old=std::exchange(edges[id].passage,p);
        for (auto& pair:live) {
            auto& j=pair.second;
            const auto& r=j.request;
            if ((j.stage==Stage::queued && j.link==id && !fits(r,p)) ||
                (j.stage==Stage::blocked && !fits(r,old) && fits(r,p))) {
                j.stage=Stage::pending;
                j.link=no_link;
            }
        }
    }
    void submit(Request r) {
        CHECK(live.emplace(r.id,Journey{r,r.origin,Stage::pending,no_link,now,now,0,0,0,0}).second);
    }
    static bool rank(const Journey* a,const Journey* b) {
        return std::tie(a->request.priority,a->ready,a->request.id)<
               std::tie(b->request.priority,b->ready,b->request.id);
    }
    void step(U32 budget) {
        admitted.clear();
        arrived.clear();
        std::vector<Journey*> pending;
        std::vector<std::vector<Journey*>> lines(edges.size());
        auto done=[&](const Journey& j) {
            arrived.push_back({j.request.id,j.start,now,j.waited+now-j.ready,j.hops});
        };
        for (auto& pair:live) {
            auto& j=pair.second;
            if (j.stage==Stage::moving && j.due==now) {
                j.node=edges[j.link].to;
                j.ready=now;
                if (j.node==j.request.destination) {done(j); continue;}
                j.stage=Stage::pending;
                j.link=no_link;
                j.entered=j.due=0;
            }
            if (j.stage==Stage::pending) pending.push_back(&j);
            if (j.stage==Stage::queued) lines[j.link].push_back(&j);
        }
        std::sort(pending.begin(),pending.end(),rank);
        for (auto* item:pending) {
            if (!budget) break;
            --budget;
            auto& j=*item;
            if (j.node==j.request.destination) {done(j);continue;}
            j.link=next(j);
            if (j.link==no_link) {j.stage=Stage::blocked; ++unreachable;continue;}
            j.stage=Stage::queued;
            lines[j.link].push_back(item);
        }
        for (LinkId id=0;id<edges.size();++id) {
            auto& line=lines[id];
            if (line.empty()) continue;
            std::sort(line.begin(),line.end(),rank);
            auto free=edges[id].passage.capacity;
            bool full=false;
            for (auto* item:line) {
                auto& j=*item;
                if (full || j.request.units>free) {
                    if (full && j.request.units<=free) ++bypass_prevented;
                    full=true;
                    continue;
                }
                free-=j.request.units;
                j.stage=Stage::moving;
                j.entered=now;
                j.due=now+edges[id].passage.ticks;
                j.waited+=now-j.ready;
                ++j.hops;
                admitted.push_back({j.request.id,id,j.request.units,now,j.due});
            }
            if (full) ++backlog;
            else ++direct;
        }
        auto by_id=[](const auto& a,const auto& b){return a.id<b.id;};
        std::sort(admitted.begin(),admitted.end(),by_id);
        std::sort(arrived.begin(),arrived.end(),by_id);
        for (auto a:arrived) CHECK(live.erase(a.id)==1);
        ++now;
    }
    void check(const Transit& t) const {
        CHECK(t.counts().total()==live.size() && t.now()==now);
        std::vector<U64> count(edges.size()),load(edges.size());
        for (const auto& [id,j]:live) {
            const auto* actual=t.find(id);
            CHECK(actual && *actual==j);
            if (j.stage==Stage::queued) { ++count[j.link]; load[j.link]+=j.request.units; }
        }
        for (LinkId i=0;i<edges.size();++i)
            CHECK(t.queue_size(i)==count[i] && t.queue_load(i)==load[i]);
    }
};

void compare(U32 seed,bool indexed,bool shared=false,bool packed=false) {
    Reference slow;
    for (U32 i=0;i<nodes;++i) {
        slow.edges.push_back({i,(i+1)%nodes,{1,8}});
        slow.edges.push_back({i,(i+2)%nodes,{2,5}});
        slow.edges.push_back({i,(i+1)%nodes,{1,3,1}});
    }
    Transit t(nodes,slow.edges,2);
    t.prefer_shared_decisions(shared);
    t.prefer_packed_moves(!packed?Transit::MovePacking::disabled:
        shared?Transit::MovePacking::combine:Transit::MovePacking::departures);
    if (indexed) CHECK(t.prepare_profiles(std::array<RouteProfile,4>{{{1,1},{2,2},{3,3},{1,4}}},
                                          std::array<LinkId,3>{0,2,5}));
    std::mt19937 gen(seed);
    auto rnd=[&](U32 n){return static_cast<U32>(gen()%n);};
    std::vector<Admission> sent;
    TripId serial=0;
    for (U32 tick=0;tick<340;++tick) {
        auto change=[&](LinkId i,Passage p) {slow.change(i,p);t.change(i,p);};
        if (tick<230) {
            if (tick%3) change(rnd(18),{1+rnd(4),rnd(9),rnd(4),rnd(3)});
            for (U32 i=0;i<5;++i) {
                ++serial;
                const Request r{(serial&1)?serial:UINT64_MAX-serial,rnd(nodes),rnd(nodes),
                                1+rnd(3),rnd(4),1+rnd(4)};
                slow.submit(r);
                CHECK(t.submit(r));
            }
        } else if (tick==230) {
            for (LinkId i=0;i<slow.edges.size();++i) change(i,{1,1000});
        }
        slow.check(t);
        const auto budget=(tick%4 && tick<230)?rnd(17):UINT32_MAX;
        slow.step(budget);
        auto got=t.step(budget,&sent);
        CHECK(sent==slow.admitted && std::ranges::equal(got,slow.arrived));
        if (tick%13==0) {
            auto copy=t.snapshot();
            std::shuffle(copy.journeys.begin(),copy.journeys.end(),gen);
            CHECK(t.restore(std::move(copy)));
        }
        slow.check(t);
    }
    CHECK(slow.live.empty() && slow.direct && slow.backlog && slow.unreachable && slow.bypass_prevented);
}
void tied() {
    std::vector<Link> roads{{0,1,{1,20}},{1,2,{1,3}},{1,3,{1,7}},{3,2,{1,1}}};
    Transit ref(4,roads),trial(4,roads);
    trial.prefer_shared_decisions(true);
    for (U32 i=0;i<20;++i) {
        Request r{i,0,2,UINT32_MAX,(i*7)%3};
        CHECK(ref.submit(r) && trial.submit(r));
    }
    for (U32 tick=0;tick<35;++tick) {
        if (tick==1) CHECK(trial.restore(ref.snapshot()));
        if (tick==2 || tick==4) {
            const Passage change{2,tick==2?0u:5u};
            ref.change(1,change);
            trial.change(1,change);
        }
        std::vector<Admission> a,b;
        auto left=ref.step(UINT32_MAX,&a);
        auto right=trial.step(UINT32_MAX,&b);
        CHECK(a==b && std::ranges::equal(left,right) && ref.snapshot()==trial.snapshot());
        if (tick==1) CHECK(trial.shared_decisions()==19 && !ref.shared_decisions());
    }
    CHECK(!trial.counts().total());
}
void ordered_queue() {
    // Ready order, out-of-order ids, higher-priority newcomers, a head
    // heavier than the remainder, and an edit that evicts part of a line.
    const std::vector<Link> roads{{0,1,{2,13}},{0,2,{9,2}},{2,1,{2,9}}};
    Transit ref(3,roads),trial(3,roads);
    trial.prefer_ordered_queues(true);
    U32 seen=0;
    for (U32 tick=0;tick<220;++tick) {
        if (tick<12) for (U32 i=0;i<50+(tick?0u:200u);++i) {
            const auto id=tick*1000+300-i;
            Request r{id,0,1,UINT32_MAX,tick<4?2u:(i+tick)%4,1+i%3};
            CHECK(ref.submit(r) && trial.submit(r));
        }
        if (tick==4) CHECK(trial.restore(ref.snapshot()));
        if (tick==8 || tick==10) trial.prefer_ordered_queues(tick==10);
        if (tick==17 || tick==20) {
            Passage pass{2,tick==17?2u:13u};
            ref.change(0,pass);
            trial.change(0,pass);
        }
        std::vector<Admission> a,b;
        auto left=ref.step(UINT32_MAX,&a);
        auto right=trial.step(UINT32_MAX,&b);
        CHECK(a==b && std::ranges::equal(left,right) && ref.snapshot()==trial.snapshot());
        CHECK(ref.queue_size(0)==trial.queue_size(0) && ref.queue_load(0)==trial.queue_load(0));
        if (tick<16) CHECK(ref.queue_position(299)==trial.queue_position(299));
        seen+=static_cast<U32>(right.size());
    }
    CHECK(trial.ordered_releases()>0 && !ref.ordered_releases() && seen==800 && !trial.counts().total());
}
void packed_moves() {
    // Equal motion at the first hop does not imply equal priority. A small
    // capacity downstream must admit the best individuals across all runs.
    const std::vector<Link> roads{{0,1,{1,200}},{1,2,{1,200}},{2,3,{10,181}},
                                  {3,4,{1,11}},{4,5,{1,61}},{3,5,{3,5,2}}};
    for (U32 profile=0;profile<24;++profile) {
        const auto mode=profile%8;
        const auto packing=profile<8?Transit::MovePacking::departures:
            profile<16?Transit::MovePacking::converge:Transit::MovePacking::combine;
        Transit ref(6,roads),trial(6,roads);
        trial.prefer_packed_moves(packing);
        trial.prefer_ordered_queues(true);
        std::array<std::uint8_t,6> filter{0,1,1,1,0,1};
        U32 seen=0;
        for (U32 t=0;t<112;++t) {
            if (t<3) for (U32 i=0;i<90;++i) {
                Request r{UINT64_MAX-100*t-i,0,i<80?5u:4u,i<45?1u:2u,1+(i*7+t)%6,i<60?1u:2u};
                CHECK(ref.submit(r) && trial.submit(r));
            }
            if (t==3) CHECK(trial.packed_moves()>0);
            if (mode==1 && (t==4 || t==16)) {
                const Passage p{1,t==4?0u:11u};
                ref.change(3,p);
                trial.change(3,p);
            }
            if (mode==2 && t==3) {
                trial.prefer_packed_moves(Transit::MovePacking::disabled);
                trial.prefer_packed_moves(packing);
            }
            if (mode==3 && t==4) {
                CHECK(trial.restore(trial.snapshot()));
                auto bad=trial.snapshot();
                bad.journeys.front().request.units=0;
                CHECK(!trial.restore(std::move(bad)));
            }
            if (mode==4 && t==3) {
                Timetable schedule{{{3,3,{0,2}}},ServiceRouting::fixed_cost};
                ref.set_timetable(schedule);
                trial.set_timetable(schedule);
            }
            if (mode==5 && t==3) {
                auto reversed=roads;
                std::reverse(reversed.begin(),reversed.end());
                Transit a(6,reversed),b(6,reversed);
                std::array<LinkId,6> continuation{5,4,3,2,1,0};
                CHECK(ref.exchange_network(a,continuation) && trial.exchange_network(b,continuation));
            }
            std::vector<Admission> a,b;
            const auto budget=mode==6 && t==12?7u:UINT32_MAX;
            const auto selection=mode==4?std::span<const std::uint8_t>{filter}:std::span<const std::uint8_t>{};
            auto left=ref.step(budget,&a,selection);
            auto right=trial.step(budget,&b,selection);
            CHECK(a==b && std::ranges::equal(left,right));
            CHECK(ref.next_action()==trial.next_action() && ref.counts().total()==trial.counts().total());
            seen+=static_cast<U32>(right.size());
            if (!mode) continue; // No forced materialization or intermediate state queries.
            if (mode==7 && t==2) {
                // Simultaneous readers of the same completed boundary.
                const auto image=ref.snapshot();
                std::array<std::jthread,6> readers;
                for (auto& reader:readers) reader=std::jthread([&] {
                    std::vector<const Journey*> pointers;
                    trial.journey_refs(pointers);
                    CHECK(pointers.size()==image.journeys.size());
                    for (U32 i=0;i<pointers.size();++i) {
                        CHECK(*pointers[i]==image.journeys[i]);
                        CHECK(trial.find(pointers[i]->request.id)==pointers[i]);
                    }
                });
            }
            if (mode!=5 || t>=3) CHECK(ref.snapshot()==trial.snapshot());
            CHECK(ref.queue_position(UINT64_MAX-45)==trial.queue_position(UINT64_MAX-45));
        }
        CHECK(seen==270 && !trial.counts().total() && !ref.packed_moves());
    }
}
void converging_packs() {
    // Two non-singleton fronts reach the junction at t=2. One chain
    // travelled one extra hop. Observe again after a bottleneck splits it.
    const std::vector<Link> links{{0,2,{2,99}},{1,3,{1,99}},{3,2,{1,99}},
        {2,4,{1,99}},{4,5,{1,99}},{5,6,{1,5}},{6,7,{1,99}}};
    for (const auto width:{8u,19u,33u}) {
        Transit a(8,links),b(8,links),c(8,links);
        b.prefer_packed_moves(Transit::MovePacking::converge);
        c.prefer_packed_moves(Transit::MovePacking::combine);
        for (U32 id=0;id<width*2;++id) {
            Request q{id,id%2,7,UINT32_MAX,(17*id)%8,1};
            CHECK(a.submit(q) && b.submit(q) && c.submit(q));
        }
        for (U32 tick=0;tick<32;++tick) {
            std::vector<Admission> x,y,z;
            const auto result=a.step(UINT32_MAX,&x);
            CHECK(std::ranges::equal(result,b.step(UINT32_MAX,&y)));
            CHECK(std::ranges::equal(result,c.step(UINT32_MAX,&z)));
            CHECK(x==y && y==z && a.snapshot()==b.snapshot() && a.snapshot()==c.snapshot());
            if (tick==3 && width<=32) CHECK(c.packed_moves()>b.packed_moves());
        }
        CHECK(!a.counts().total() && !b.counts().total() && !c.counts().total());
    }
}
int main() {
    converging_packs();
    compare(247,true);
    compare(362,false);
    compare(253,true,true);
    compare(486,false,true);
    compare(625,true,false,true);
    compare(326,false,true,true);
    packed_moves();
    tied();
    ordered_queue();
}
