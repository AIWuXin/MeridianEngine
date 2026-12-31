#pragma once

#include "scenario.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <sstream>

namespace lab::proof {

// Compare structured values, not their object representation or a hash.
// The first failure carries enough context to rerun up to this boundary.
struct Difference {
    Tick tick=0,checkpoint=0;
    std::string last_input="initial";
    [[noreturn]] void fail(std::string_view phase,U64 object,U64 expected,U64 actual,
                           U64 index=0,U64 field=0,std::optional<U64> subject={}) const {
        std::ostringstream msg;
        msg<<"version=1 seed="<<Population::seed<<" divergence_tick="<<tick<<" checkpoint="<<checkpoint
           <<" phase="<<phase<<" object="<<object<<" index="<<index<<" field="<<field
           <<" expected="<<expected<<" actual="<<actual<<" recent_input="<<last_input;
        if (subject) msg<<" subject="<<*subject;
        throw std::runtime_error(msg.str());
    }
    void value(std::string_view name,U64 object,U64 a,U64 b) const {
        if (a!=b) fail(name,object,a,b);
    }
    template<class A,class B,class Project>
    void rows(std::string_view name,U64 object,const A& a,const B& b,Project project) const {
        const auto common=std::min<std::size_t>(a.size(),b.size());
        for (std::size_t i=0;i<common;++i) {
            if constexpr (requires {a[i]==b[i];}) {
                if (a[i]==b[i]) continue;
            }
            const auto x=project(a[i]),y=project(b[i]);
            for (std::size_t f=0;f<x.size();++f) if (x[f]!=y[f]) {
                std::optional<U64> subject;
                if constexpr (requires {a[i].id;}) subject=a[i].id;
                else if constexpr (requires {a[i].request.id;}) subject=a[i].request.id;
                else if constexpr (requires {a[i].member.value();}) subject=a[i].member.value();
                fail(name,object,x[f],y[f],i,f,subject);
            }
        }
        if (a.size()!=b.size()) {
            std::optional<U64> subject;
            if constexpr (requires {a[common].id;b[common].id;})
                subject=common<a.size()?a[common].id:b[common].id;
            else if constexpr (requires {a[common].member.value();b[common].member.value();})
                subject=common<a.size()?a[common].member.value():b[common].member.value();
            fail(std::string(name)+"_size",object,a.size(),b.size(),common,0,subject);
        }
    }
    template<class A,class B>
    void integers(std::string_view name,U64 id,const A& a,const B& b) const {
        if (std::ranges::equal(a,b)) return;
        rows(name,id,a,b,[](auto v){return std::array<U64,1>{v};});
    }
    void traffic(std::string_view name,U64 object,const TrafficLog& a,const TrafficLog& b) const {
        rows(name,object,a.requests,b.requests,[](const Request& r){
            return std::array<U64,6>{r.id,r.origin,r.destination,r.access,r.priority,r.units};
        });
        rows("admission",object,a.admissions,b.admissions,[](const Admission& r){
            return std::array<U64,5>{r.id,r.link,r.entered,r.due,r.units};
        });
        rows("arrival",object,a.arrivals,b.arrivals,[](const Arrival& r){
            return std::array<U64,5>{r.id,r.start,r.finish,r.waited,r.hops};
        });
    }
    void manifest(U64 id,const Manifest& a,const Manifest& b) const {
        traffic("departure",id,a,b);
        rows("transfer",id,a.transfers,b.transfers,[](const Transfer& r){
            return std::array<U64,3>{r.from,r.to,r.amount};
        });
        rows("ledger",id,a.receipts,b.receipts,[](const Receipt& r){
            return std::array<U64,10>{r.key.tick,r.key.phase,r.key.source,r.key.sequence,r.key.payload,
                r.ticket,static_cast<U64>(r.result),r.account,r.required,r.available};
        });
    }
    void commands(std::string_view name,const std::vector<Event>& a,const std::vector<Event>& b) const {
        rows(name,0,a,b,[](const Event& e){
            return std::array<U64,5>{e.tick,e.phase,e.source,e.sequence,e.payload};
        });
    }
    void events(const StepLog& a,const StepLog& b) const {
        value("cities",0,a.cities.size(),b.cities.size());
        for (std::size_t i=0;i<a.cities.size();++i) manifest(i,a.cities[i],b.cities[i]);
        manifest(UINT32_MAX,a.region,b.region);
        rows("ownership",0,a.moves,b.moves,[](const Move& m){
            return std::array<U64,4>{m.member.value(),m.from,m.to,m.units};
        });
        rows("accrual",0,a.credits,b.credits,[](const Increment& r){
            return std::array<U64,2>{r.group,r.amount};
        });
        rows("completion",0,a.work.hits,b.work.hits,[](const MeterHit& m){
            return std::array<U64,4>{m.id,static_cast<U64>(m.rate),m.target,m.unused};
        });
        rows("join",0,a.work.joins,b.work.joins,[](const MeterEdit& e){
            return std::array<U64,7>{e.id,e.before.value,e.before.target,static_cast<U64>(e.before.rate),
                e.after.value,e.after.target,static_cast<U64>(e.after.rate)};
        });
        std::size_t i=0,j=0;
        for (;;) {
            while (i<a.wakes.size() && a.wakes[i].empty()) ++i;
            while (j<b.wakes.size() && b.wakes[j].empty()) ++j;
            if (i==a.wakes.size() || j==b.wakes.size()) {
                if (i==a.wakes.size() && j==b.wakes.size()) break;
                fail("town_order",i,i==a.wakes.size()?UINT64_MAX:a.wakes[i].place,
                                    j==b.wakes.size()?UINT64_MAX:b.wakes[j].place);
            }
            value("town_order",i,a.wakes[i].place,b.wakes[j].place);
            traffic("town_start",a.wakes[i].place,a.wakes[i],b.wakes[j]);
            ++i;
            ++j;
        }
    }
    template<class Table,std::size_t... I>
    void pages(std::string_view name,const Table& a,const Table& b,Range selected,
               std::index_sequence<I...>) const {
        value(name,0,a.size(),b.size());
        value(name,0,a.extent(),b.extent());
        if (selected.begin==selected.end) return;
        for (U32 p=selected.begin/Table::page_size;p<=(selected.end-1)/Table::page_size;++p) {
            auto x=a.page(p),y=b.page(p);
            integers("generations",p,x.generations(),y.generations());
            (integers(name,U64{p}*16+I,x.template column<I>(),y.template column<I>()),...);
        }
    }
    void roster(const Population& a,const Population& b,bool all) const {
        // Every page on small runs. On the planetary run inspect each
        // touched page plus the full canonical snapshots at the barriers.
        const auto work=periodic_slice(a.groups.size(),tick,Population::period);
        const auto part=all?Range{0,a.groups.size()}:work;
        pages("groups",a.groups,b.groups,part,std::make_index_sequence<6>{});
        pages("rows",a.rows,b.rows,{part.begin*4,part.end*4},std::make_index_sequence<9>{});
        for (U32 i=work.begin;i<work.end;++i) {
            auto g=a.groups.page(i/Population::block);
            const auto k=i-g.first();
            value("account",i,1'000'000+(draw(Population::seed,i,0,0)&4095),
                  g.column<0>()[k]+g.column<1>()[k]);
            value("account_updates",i,tick/Population::period+1,g.column<4>()[k]);
            value("account_time",i,tick,g.column<5>()[k]);
        }
    }
    void city(const Scenario& a,const Scenario& b,U32 i,bool all) const {
        const auto& x=a.cities[i];
        const auto& y=b.cities[i];
        const auto& first=a.freight[i];
        const auto& second=b.freight[i];
        first.check(x);
        second.check(y);
        value("city_clock",i,tick+1,x.transport.now());
        value("city_clock",i,x.transport.now(),y.transport.now());
        value("outbound",i,x.digest,y.digest);
        value("delivered",i,x.delivered,y.delivered);
        value("sent",i,x.sent,y.sent);
        value("wait",i,x.wait_total,y.wait_total);
        value("hops",i,x.hops,y.hops);
        value("bridge",i,x.blocked(),y.blocked());
        value("receipts",i,first.checksum,second.checksum);
        value("received",i,first.received,second.received);
        value("return_path",i,!!x.back,!!y.back);
        if (x.back) {
            value("inbound",i,x.back->digest,y.back->digest);
            value("home_wait",i,x.back->wait,y.back->wait);
            value("home_hops",i,x.back->hops,y.back->hops);
            value("home_sent",i,x.back->sent,y.back->sent);
            value("home_arrivals",i,x.back->arrived,y.back->arrived);
        }
        if (!all) return;
        const auto l=x.transport.snapshot(),r=y.transport.snapshot();
        rows("journey",i,l.journeys,r.journeys,[](const Journey& j){
            const auto& q=j.request;
            return std::array<U64,15>{q.id,q.origin,q.destination,q.access,q.priority,q.units,
                j.node,static_cast<U64>(j.stage),j.link,j.start,j.ready,j.entered,j.due,j.waited,j.hops};
        });
        rows("road",i,l.links,r.links,[](const Link& e){
            return std::array<U64,6>{e.from,e.to,e.passage.ticks,e.passage.capacity,e.passage.access,e.passage.penalty};
        });
        value("timetable",i,1,l.timetable==r.timetable);
        value("next_action",i,x.transport.next_action(),y.transport.next_action());
        rows("resident",i,x.local,y.local,[](const Crossing::Local& q){
            return std::array<U64,5>{q.home,q.target,q.start,q.finish,q.wait};
        });
        for (U32 k=0;k<Crossing::requests;++k) value("ticket",k,first.ticket(k),second.ticket(k));
        const auto f=first.snapshot(),g=second.snapshot();
        integers("shipment_totals",i,f.totals,g.totals);
        value("book",i,1,f.state.snapshot()==g.state.snapshot());
        Scenario::CityImage u,v;
        u.capture(x); v.capture(y);
        integers("city_stats",i,u.stats,v.stats);
    }
    void boundary(const Scenario& a,const Scenario& b,bool all) const {
        value("clock",0,tick+1,a.calendar.now());
        value("clock",0,tick+1,b.calendar.now());
        commands("batch",a.batch,b.batch);
        commands("future",a.calendar.snapshot(),b.calendar.snapshot());
        roster(a.population,b.population,all);
        value("city_count",0,a.cities.size(),b.cities.size());
        value("freight_count",0,a.freight.size(),b.freight.size());
        value("regions_present",0,!!a.districts,!!b.districts);
        value("towns_present",0,!!a.settlements,!!b.settlements);
        for (U32 i=0;i<a.cities.size();++i) city(a,b,i,all);
        if (a.districts) {
            a.districts->check();
            b.districts->check();
            value("regional",0,a.districts->signature(),b.districts->signature());
            value("transfers",0,a.districts->active(),b.districts->active());
        }
        if (a.settlements) {
            const auto& left=*a.settlements;
            const auto& right=*b.settlements;
            value("local_clock",0,tick+1,left.now());
            value("local_clock",0,tick+1,right.now());
            value("local_digest",0,left.totals().digest,right.totals().digest);
            value("local_stats",0,1,left.totals()==right.totals());
            value("local_load",0,1,left.active()==right.active());
            if (tick%128==0) {
                value("town_loads",0,1,std::ranges::equal(left.loads(),right.loads()));
                value("town_count",0,left.towns().size(),right.towns().size());
                for (U32 i=0;i<left.towns().size();++i)
                    integers("memory",i,left.records(i),right.records(i));
            }
        }
        value("production",0,a.workshops->signature(),b.workshops->signature());
        if (all) {
            const auto x=a.workshops->freeze(),y=b.workshops->freeze();
            integers("counters",0,x.counts,y.counts);
            const auto m=x.state.snapshot(),n=y.state.snapshot();
            value("meter_clock",0,m.now,n.now);
            value("meter_count",0,m.rows.size(),n.rows.size());
            for (U32 id=0;id<m.rows.size();++id)
                value("meter_due",id,a.workshops->due(id).value_or(0),b.workshops->due(id).value_or(0));
            rows("meter",0,m.rows,n.rows,[](const Meter& r){
                return std::array<U64,3>{r.value,r.target,static_cast<U64>(r.rate)};
            });
        }
    }
};
} // namespace lab::proof
