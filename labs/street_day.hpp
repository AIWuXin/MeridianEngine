#pragma once
#include "streets.hpp"
#include <meridian/codec.hpp>
#include <bit>
#include <numeric>
#include <sstream>

namespace lab::city {
struct Assignment {
    U32 home,job;
    bool operator==(const Assignment&) const=default;
};
struct Outcome {
    U32 finish=UINT32_MAX,wait{},hops{},crossings{};
    bool operator==(const Outcome&) const=default;
};
struct StreetTotals {
    U32 sent{},arrived{},last{},via_main{},via_north{};
    U64 waits{},hops{},elapsed{};
    bool operator==(const StreetTotals&) const=default;
};

// Stress every registered entrance, in both directions. This independent
// lab deliberately sends 100% of its roster out and back in a single day.
class StreetDay {
public:
    static constexpr U32 duration=6000,return_at=3000,rush=720;
    static constexpr U32 close_at=360,reopen_at=1300;
    static constexpr U64 seed=0xdb6824c622ULL;
    static constexpr U32 schema=0x53440101;
    const Streets& roads;
    const U32 residents;
    const bool disruption;
    Transit transit;
    std::vector<Assignment> people;
    std::vector<Outcome> results;
    std::array<StreetTotals,2> stats{};
    U64 content{},roster{};
    double setup_ms{},index_ms{};
    static constexpr U32 index_mode=1;
    explicit StreetDay(const Streets& network,U32 count=100'000,bool closure=true,U32 solver=index_mode,
                       U64 assignment_seed=seed)
        :roads(network),residents(count),disruption(closure),
        transit(roads.graph().nodes(),roads.copy()),people(count),results(std::size_t{count}*2) {
        require(count && count<=100'000 && solver<=2,"invalid street workload");
        Stopwatch timer;
        assign(assignment_seed);
        transit.reserve_capacity(count);
        observe.assign(roads.graph().links().size(),0);
        for (U32 i=0;i<4;++i) observe[roads.bridge[i]]=static_cast<std::uint8_t>(i+1);
        crossing.reserve(128);
        setup_ms=timer.ms();
        timer={};
        // Mode 2 is a plain network for a host with shared direction
        // tables. It can always fall back to the generic solver.
        if (solver!=2) require(transit.prepare_routes(UINT32_MAX,std::span{roads.bridge}.first(2)),
            "street topology limit");
        if (solver==1) require(transit.prepare_hubs(),"street hub budget exceeded");
        index_ms=timer.ms();
    }
    U32 now() const noexcept {return static_cast<U32>(transit.now());}
    bool complete() const {return now()==duration && stats[1].arrived==residents;}
    U32 start(U32 id,U32 leg) const noexcept {return id*rush/residents+leg*return_at;}
    bool closed() const noexcept {return disruption && now()>close_at && now()<=reopen_at;}
    const Door& door(U32 id,bool job) const {
        const auto& p=people.at(id);
        return job?roads.work[p.job]:roads.homes[p.home];
    }
    Request request(U32 id,U32 leg) const {
        return {id,door(id,leg!=0).node,door(id,leg==0).node};
    }
    const Outcome& outcome(U32 id,U32 leg) const {return results.at(leg*residents+id);}
    void step() {
        const auto tick=now(),leg=tick/return_at;
        require(tick<duration,"street day complete");
        if (disruption && (tick==close_at || tick==reopen_at)) {
            for (auto n:{0u,1u}) {
                auto link=roads.bridge[n];
                auto passage=roads.graph().links()[link].passage;
                if (tick==close_at) passage.capacity=0;
                transit.change(link,passage);
            }
        }
        auto& s=stats[leg];
        if (tick==return_at)
            require(stats[0].arrived==residents && !transit.counts().total(),"first shift still active");
        while (s.sent<residents && start(s.sent,leg)==tick) {
            require(transit.submit(request(s.sent,leg)),"street request rejected");
            ++s.sent;
        }
        auto arrived=transit.step(UINT32_MAX,&crossing,observe);
        auto base=leg*residents;
        for (auto& a:crossing) {
            const auto k=observe[a.link]-1;
            require(k>=0 && k<4 && a.entered==tick && a.due==tick+4 && (k>=2 || !closed()),
                "invalid bridge entry");
            auto& data=results[base+a.id];
            data.crossings|=1u<<k;
        }
        for (auto& a:arrived) {
            const auto id=static_cast<U32>(a.id);
            auto& data=results[base+id];
            require(a.id<residents && a.finish==tick && start(id,leg)==a.start &&
                a.finish>=a.start+a.hops+a.waited && data.finish==UINT32_MAX,"street arrival mismatch");
            data.finish=tick;
            data.wait=static_cast<U32>(a.waited);
            data.hops=static_cast<U32>(a.hops);
            add(s,data,start(id,leg));
        }
        const auto counts=transit.counts();
        require(!counts.pending && !counts.blocked && s.arrived+counts.total()==s.sent,
            "lost or stranded commuter");
    }
    U64 digest() const noexcept {
        auto value=content;
        for (U32 i=0;i<results.size();++i) {
            auto& x=results[i];
            value=mix64(value^draw(x.finish,x.wait,x.hops,x.crossings)^i);
        }
        return value;
    }
    SaveInfo info() const noexcept {return {schema+static_cast<U32>(disruption),content,now()};}
    void write(ArchiveWriter& out) const {
        require(out.info()==info(),"different street save header");
        write_transit(out,1,transit.snapshot());
        std::vector<U32> columns;
        columns.reserve(results.size()*4);
        for (auto field:{&Outcome::finish,&Outcome::wait,&Outcome::hops,&Outcome::crossings})
            for (auto& x:results) columns.push_back(x.*field);
        out.begin({2,1,columns.size()*sizeof(U32)});
        out.array<U32>(columns);
        out.end();
    }
    std::string save() const {
        std::ostringstream file(std::ios::binary);
        ArchiveWriter out(file,info(),ArchivePacking::compact);
        write(out);
        out.finish();
        return file.str();
    }
    // Reader and all derived counters are detached. The only destructive
    // operation is Transit::restore, after validation and the final footer.
    void load(const std::string& bytes) {
        std::istringstream stream(bytes,std::ios::binary);
        ArchiveReader in(stream,{64ull<<20,2});
        load(in);
    }
    void load(ArchiveReader& in) {
        auto head=in.info();
        require(head.schema==info().schema && head.content==content && head.tick<=duration,
            "different street content");
        const auto tick=static_cast<U32>(head.tick);
        auto t=read_transit(in,1,{roads.graph().nodes(),static_cast<U32>(observe.size()),residents,0});
        auto links=roads.copy();
        if (disruption && tick>close_at && tick<=reopen_at)
            for (auto i:{0,1}) links[roads.bridge[i]].passage.capacity=0;
        require(t.nodes==roads.graph().nodes() && t.now==tick && t.links==links && t.timetable==Timetable{},
            "different street graph");
        const auto header=in.expect(2);
        require(header.bytes==results.size()*4*sizeof(U32),"wrong street record count");
        std::vector<Outcome> copy(results.size());
        std::vector<U32> column(copy.size());
        for (auto field:{&Outcome::finish,&Outcome::wait,&Outcome::hops,&Outcome::crossings}) {
            in.array<U32>(column);
            for (U32 i=0;i<copy.size();++i) copy[i].*field=column[i];
        }
        in.end();
        in.finish();
        std::array<StreetTotals,2> summary{};
        auto it=t.journeys.begin();
        for (U32 leg=0;leg<2;++leg) for (U32 id=0;id<residents;++id) {
            auto at=start(id,leg);
            auto& data=copy[leg*residents+id];
            require(data.crossings<16,"unexpected street crossing");
            if (at>=tick) {
                require(data==Outcome{},"future street result");
                continue;
            }
            ++summary[leg].sent;
            if (data.finish!=UINT32_MAX) {
                const bool shared=door(id,false).node==door(id,true).node;
                require(data.finish<tick && data.finish<(leg+1)*return_at &&
                    U64{at}+data.wait+data.hops<=data.finish &&
                    (shared?data.finish==at && !data.crossings:data.hops>0) &&
                    std::popcount(data.crossings)<=static_cast<int>(data.hops),"invalid street result");
                add(summary[leg],data,at);
            } else {
                require(tick<(leg+1)*return_at && it!=t.journeys.end() &&
                    it->request==request(id,leg) && it->start==at && !data.wait && !data.hops &&
                    (it->stage==Stage::moving || it->stage==Stage::queued) &&
                    it->request.origin!=it->request.destination &&
                    static_cast<U64>(std::popcount(data.crossings))<=it->hops,"missing street trip");
                if (it->stage==Stage::moving) {
                    require(it->link<links.size() && it->due>it->entered &&
                        it->due-it->entered==links[it->link].passage.ticks,"invalid street duration");
                    const auto span=observe[it->link];
                    require(!span || ((data.crossings&(1u<<(span-1))) &&
                        (span>2 || !disruption || it->entered<close_at || it->entered>=reopen_at)),
                        "invalid bridge admission");
                }
                ++it;
            }
        }
        require(it==t.journeys.end() && transit.restore(std::move(t)),"street queue recovery");
        stats=summary;
        results.swap(copy);
    }
private:
    std::vector<std::uint8_t> observe;
    std::vector<Admission> crossing;
    static void add(StreetTotals& s,const Outcome& o,U32 start_at) noexcept {
        ++s.arrived;
        s.last=std::max(s.last,o.finish);
        s.waits+=o.wait;
        s.hops+=o.hops;
        s.elapsed+=o.finish-start_at;
        s.via_main+=(o.crossings&3)!=0;
        s.via_north+=(o.crossings&12)!=0;
    }
    void assign(U64 assignment_seed) {
        content=draw(assignment_seed,roads.digest,residents,disruption);
        const auto size=static_cast<U32>(roads.homes.size());
        U32 stride=7919;
        while (std::gcd(stride,size)!=1) ++stride;
        const U32 offset=static_cast<U32>((41+(assignment_seed^seed)%size)%size);
        for (U32 id=0;id<residents;++id) {
            auto& p=people[id];
            p.home=static_cast<U32>((U64{id}*stride+offset)%size);
            auto origin=location(roads.homes[p.home].cell);
            // One quarter of the sample accepts a distant assignment.
            // The rest favor nearby workplaces from eight offered places.
            const auto offers=id%4?8u:1u;
            double distance=1.e20;
            for (U32 j=0;j<offers;++j) {
                const auto slot=static_cast<U32>(draw(assignment_seed,id,3,j)%roads.work.size());
                auto d=location(roads.work[slot].cell)-origin;
                auto len=std::abs(d.x)+std::abs(d.y);
                if (len<distance) {distance=len;p.job=slot;}
            }
            content=mix64(content^draw(id,p.home,p.job,2));
            roster=mix64(roster^draw(seed,id,roads.homes[p.home].plot,roads.work[p.job].plot));
        }
    }
};
} // namespace lab::city
