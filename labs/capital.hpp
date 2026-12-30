#pragma once
#include "crossing.hpp"
#include "street_tables.hpp"
#include <meridian/codec.hpp>
#include <numeric>

namespace lab::city {

// Optional replacement for district zero of the composite workload. The
// four members of each team occupy one house and work at one address.
// These are global row numbers 0..39,999. No extra population table.
struct Capital {
    struct Pair {U32 house,job;};
    Streets roads;
    std::vector<Pair> teams;
    static constexpr U32 residents=Crossing::requests;
    U64 roster{};
    static constexpr U64 seed=0x6d6574726f303031ULL;
    explicit Capital(const SiteView& sites)
        :roads(sites,Streets::Width::narrow),teams(Crossing::requests/4) {
        const auto size=static_cast<U32>(roads.homes.size());
        U32 stride=7919;
        while (std::gcd(stride,size)!=1) ++stride;
        roster=mix64(seed^roads.digest);
        for (U32 i=0;i<teams.size();++i) {
            auto& t=teams[i];
            t.house=static_cast<U32>((U64{i}*stride+41)%size);
            auto origin=location(roads.homes[t.house].cell);
            auto best=UINT32_MAX;
            const U32 options=i%4?8u:1u;
            for (U32 k=0;k<options;++k) {
                auto slot=static_cast<U32>(draw(seed,i,3,k)%roads.work.size());
                auto d=location(roads.work[slot].cell)-origin;
                auto len=static_cast<U32>(std::abs(d.x)+std::abs(d.y));
                if (len<best) {best=len;t.job=slot;}
            }
            roster=mix64(roster^draw(seed,i,roads.homes[t.house].plot,roads.work[t.job].plot));
        }
    }
    // Geography and assignments are immutable. New sessions share the
    // recipe, never a running transport, queue, schedule or ledger.
    static std::shared_ptr<const Capital> reference() {
        static const auto data=std::make_shared<const Capital>(District{}.view);
        return data;
    }
    const Door& door(U32 id,bool work) const {
        const auto& team=teams.at(id/4);
        return work?roads.work[team.job]:roads.homes[team.house];
    }
    Crossing create(bool indexed=true) const {
        std::vector<Crossing::Local> entries(Crossing::roster,{no_node,no_node,UINT64_MAX});
        for (U32 i=0;i<Crossing::requests;++i)
            entries[i]={door(i,false).node,door(i,true).node,i/(Crossing::requests/Crossing::rush)};
        Crossing result{42,roads.graph().nodes(),roads.copy(),roads.bridge,std::move(entries)};
        if (indexed) StreetTables::attach(roads,result.transport);
        return result;
    }
    static Tick count(Tick phase,Tick begin) noexcept {
        return phase<=begin?0:std::min<Tick>(phase-begin,Crossing::rush)*
            (Crossing::requests/Crossing::rush);
    }
    void check(const Journey& j,const Crossing& c,Tick day,Tick phase) const {
        const auto& q=j.request;
        bool home=phase>Crossing::return_at;
        const Tick offset=home?Crossing::return_at:0;
        require(q.id<count(phase,offset) && !q.priority && q.units==1 && q.access==UINT32_MAX &&
            q.origin!=q.destination && (j.stage==Stage::moving || j.stage==Stage::queued),
            "invalid expanded trip");
        const auto& p=c.local[static_cast<U32>(q.id)];
        require(j.start==day+offset+p.start && q.origin==(home?p.target:p.home) &&
                q.destination==(home?p.home:p.target),"wrong expanded trip endpoints");
        if (j.stage==Stage::moving) {
            auto links=roads.graph().links();
            require(j.link<links.size() && j.due>j.entered &&
                    j.due-j.entered==links[j.link].passage.ticks,"wrong expanded travel time");
            if (c.blocked() && (j.link==roads.bridge[0] || j.link==roads.bridge[1]))
                require(j.entered<day+Crossing::close_at,"admitted during bridge closure");
        }
    }
    struct ReturnImage {
        std::array<U64,5> stats{};
        std::vector<U64> pairs;
        void capture(const Crossing::ReturnFlow& b) {
            stats={b.sent,b.arrived,b.digest,b.wait,b.hops};
            pairs.clear();
            pairs.reserve(Crossing::requests*2);
            for (auto& p:b.timings) {
                pairs.push_back(p.finish);
                pairs.push_back(p.wait);
            }
        }
        void write(ArchiveWriter& out,U32& tag) const {
            out.begin({tag++,1,stats.size()*8ULL+pairs.size()*8ULL});
            out.array<U64>(stats);
            out.array<U64>(pairs);
            out.end();
        }
        static void read(ArchiveReader& in,U32& tag,Crossing& c,Tick day,Tick phase,
                         std::span<const Tick> walk) {
            auto& b=*c.back;
            std::array<U64,5> totals{};
            require(in.expect(tag++).bytes==totals.size()*8ULL+Crossing::requests*16ULL,
                    "wrong return register size");
            in.array<U64>(totals);
            require(totals[0]==count(phase,Crossing::return_at) && totals[1]<=totals[0] &&
                totals[0]-totals[1]==(c.returning()?c.transport.counts().total():0),
                "unbalanced return register");
            const auto person_ticks=(day+phase)*Crossing::requests;
            require(totals[3]<=person_ticks && totals[4]<=person_ticks-totals[3],
                    "return counters exceed elapsed person-time");
            b.sent=static_cast<U32>(totals[0]);
            b.arrived=static_cast<U32>(totals[1]);
            b.digest=totals[2];
            b.wait=totals[3];
            b.hops=totals[4];
            std::vector<U64> all(Crossing::requests*2);
            in.array<U64>(all);
            in.end();
            U64 wait=0;
            for (U32 i=0;i<Crossing::requests;++i) {
                auto& t=b.timings[i];
                t={all[2*i],all[2*i+1]};
                const bool delivered=i<b.sent && !c.transport.find(i);
                const Tick earliest=Crossing::return_at+c.local[i].start;
                require(Crossing::receipt(t.finish,t.wait,day,phase,earliest,delivered,walk[i/4]),
                        "invalid return receipt");
                wait+=t.wait;
            }
            require(day?b.wait>=wait:b.wait==wait,"wrong homeward wait");
        }
    };
};
} // namespace lab::city
