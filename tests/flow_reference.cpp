#include "check.hpp"
#include <meridian/transit.hpp>
#include <algorithm>
#include <array>
#include <map>
#include <random>
#include <tuple>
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

void compare(U32 seed,bool indexed) {
    Reference slow;
    for (U32 i=0;i<nodes;++i) {
        slow.edges.push_back({i,(i+1)%nodes,{1,8}});
        slow.edges.push_back({i,(i+2)%nodes,{2,5}});
        slow.edges.push_back({i,(i+1)%nodes,{1,3,1}});
    }
    Transit t(nodes,slow.edges,2);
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
int main() { compare(247,true); compare(362,false); }
