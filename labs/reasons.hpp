#pragma once
#include "workshops.hpp"
#include <meridian/history.hpp>
#include <array>

namespace lab::reasons {
// An observer for one deterministic day in the first city. The same
// commuter IDs are used for both bridge policies. No camera input.
enum Kind : U32 { dispatched=1,shut,displaced,crossed,delivered,finished };
struct Member {
    TicketId ticket{};
    Tick start{},lost_place{},entered{},joined{},wait{};
    LinkId link=no_link;
    bool operator==(const Member&) const=default;
};
struct Team {
    std::array<Member,4> people{};
    Tick finish{};
    U64 target{};
    bool operator==(const Team&) const=default;
};
constexpr U32 people=Crossing::requests,groups=people/4;
constexpr HistoryCapacity budget{people*4+1,people*5};
constexpr Tick deadline=800;

// All fact timestamps count completed intervals, as seen by Workshops.
struct Day {
    CausalHistory history{budget};
    std::vector<FactId> roots=std::vector<FactId>(groups);
    U64 checksum{},observations{},moved{},late{};
    U32 affected{};
    explicit Day(bool close,bool filter=true) {
        std::vector<FactId> chain(people);
        auto city=std::make_unique<Crossing>(42);
        Shipments book;
        Workshops jobs;
        jobs.initialize(1,Crossing::roster/4,1);
        std::vector<Admission> passages;
        std::vector<std::uint8_t> mask;
        if (filter) {
            mask.resize(city->transport.network().links().size());
            mask[0]=mask[2]=mask[4]=1;
        }
        std::vector<U32> complete;
        auto& traffic=city->transport;
        for (Tick tick=0;tick<Crossing::cycle;++tick) {
            const auto now=tick+1;
            if (close && tick==Crossing::close_at) {
                const auto closure=history.append({now,0,0,shut});
                for (U32 i=0;i<city->sent;++i) {
                    auto* j=traffic.find(i);
                    if (!j || j->stage!=Stage::queued || j->link!=0) continue;
                    chain[i]=history.append({now,i,tick-j->ready,displaced},{closure,chain[i]});
                    ++affected;
                }
            }
            const auto before=city->sent;
            auto arrived=city->step(close,UINT32_MAX,&passages,mask);
            book.step(*city,before,arrived);
            for (U32 i=before;i<city->sent;++i) {
                const auto token=book.ticket(i);
                require(token && book.lookup(token),"no dispatch receipt");
                chain[i]=history.append({now,i,token,dispatched});
            }
            observations+=passages.size();
            for (auto a:passages) {
                if (a.link>=6) continue;
                require(a.id<people && !(a.link&1) && a.entered==tick,"unexpected crossing");
                auto& previous=chain[static_cast<U32>(a.id)];
                previous=history.append({now,a.id,a.link,crossed},{previous});
                ++moved;
            }
            for (const auto& a:arrived) {
                auto id=static_cast<U32>(a.id);
                require(!book.ticket(id) && a.finish==tick,"missing receipt");
                chain[id]=history.append({now,id,a.waited,delivered},{chain[id]});
            }
            jobs.receive(0,arrived);
            jobs.step(now,{city.get(),1},&complete);
            for (auto group:complete) {
                const auto view=jobs.describe(*city,group*4);
                require(!roots[group] && view.finish==now && view.due==deadline,"wrong completion");
                late+=now>deadline;
                roots[group]=history.append({now,group,view.target,finished},
                    std::span{chain}.subspan(group*4,4));
            }
        }
        const auto work=jobs.audit(Crossing::cycle,{city.get(),1},{&book,1});
        checksum=mix64(city->digest+work+book.audit());
        require(affected==city->affected && moved==people && history.first()==1 &&
            std::find(roots.begin(),roots.end(),0)==roots.end(),"incomplete shift");
    }
    // Recover the readout from the evidence graph alone. Neither the
    // simulator nor its per-person arrays are kept alive for the query.
    Team describe(U32 group) const {
        auto proof=history.explain(roots.at(group));
        require(proof.complete() && !proof.records.empty(),"expired evidence");
        Team result;
        const auto& end=proof.records.back();
        require(end.fact.kind==finished && end.fact.subject==group && end.causes.size()==4,
            "wrong explanation root");
        result.finish=end.fact.tick;
        result.target=end.fact.value;
        for (auto& item:proof.records) {
            const auto& fact=item.fact;
            if (fact.kind==finished || fact.kind==shut) continue;
            require(fact.subject/4==group,"foreign team member");
            auto& person=result.people[fact.subject%4];
            switch (fact.kind) {
            case dispatched:
                require(!person.ticket && item.causes.empty(),"duplicate dispatch");
                person.ticket=fact.value; person.start=fact.tick;
                break;
            case displaced:
                require(person.ticket && item.causes.size()==2,"missing bridge order");
                person.lost_place=fact.tick;
                break;
            case crossed:
                require(person.ticket && person.link==no_link && item.causes.size()==1,
                        "wrong crossing");
                person.link=static_cast<LinkId>(fact.value); person.entered=fact.tick;
                break;
            case delivered:
                require(person.link!=no_link && !person.joined && item.causes.size()==1,
                        "no actual crossing");
                person.joined=fact.tick; person.wait=fact.value;
                break;
            default: throw std::logic_error("unexpected shift fact");
            }
        }
        U64 starts=0;
        for (auto m:result.people) {
            require(m.start && m.start<=m.entered && m.entered<m.joined &&
                m.joined<result.finish && m.wait<=m.joined-m.start,"invalid shift times");
            starts+=m.joined;
        }
        require((starts+result.target+3)/4==result.finish,"history and meter disagree");
        return result;
    }
};
struct PolicyPair {
    Day open{false},closed{true};
    U32 slipped{},recovered{},witness{},delay{};
    PolicyPair() {
        for (U32 group=0;group<groups;++group) {
            const auto base=open.describe(group),test=closed.describe(group);
            require(base.target==test.target,"different workload");
            if (base.finish>deadline && test.finish<=deadline) ++recovered;
            const bool missed=base.finish<=deadline && test.finish>deadline;
            if (missed) ++slipped;
            for (U32 i=0;i<4;++i) {
                const auto& a=base.people[i];
                const auto& b=test.people[i];
                require(a.ticket==b.ticket && a.start==b.start,"different assignments");
                if (!missed || !b.lost_place || test.finish<=base.finish+delay) continue;
                delay=static_cast<U32>(test.finish-base.finish);
                witness=group*4+i;
            }
        }
        require(delay && closed.late+recovered==open.late+slipped,"missing policy delta");
    }
};
} // namespace lab::reasons
