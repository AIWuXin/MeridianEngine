#include "crossing.hpp"
#include <meridian/ledger.hpp>
#include <meridian/meters.hpp>
#include <array>
#include <tuple>

namespace {
using namespace lab;
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U32 people=Crossing::requests,sites=static_cast<U32>(Crossing::sinks.size());
constexpr Tick expand_at=148,slow_at=205,normal_at=265,merge_at=302,stop_at=380;
constexpr U32 source=0,spent=sites+1,quota=spent+1,output=quota+1;
using Counts=std::array<U32,sites>;
struct Job {
    Tick arrival=UINT64_MAX,finish=UINT64_MAX;
    U32 site{},work{},goal{};
    bool operator==(const Job&) const=default;
};
struct Report {
    std::vector<Job> jobs=std::vector<Job>(people);
    Counts complete{},pending{},late{};
    U64 work{},digest{};
    bool operator==(const Report&) const=default;
};

U32 station(const Crossing& city,U32 id) {
    auto y=city.local[id].target/Crossing::width;
    auto place=std::find(Crossing::sinks.begin(),Crossing::sinks.end(),y);
    require(place!=Crossing::sinks.end(),"missing work station");
    return static_cast<U32>(place-Crossing::sinks.begin());
}
U32 speed(U32 id,Tick t) {
    if (t>=slow_at && t<normal_at && id%7<3) return 1;
    return 2+id%3;
}

// One physical input per trip. On completion, consume the input and
// transfer one preissued output entitlement in the same ledger operation.
// A late shipment is still stock. Incomplete jobs never produce output.
struct Accounts {
    static std::vector<Account> opening() {
        std::vector<Account> data(output+sites,{1,0});
        data[source].stock=people;
        data[quota]={2,people};
        for (U32 i=0;i<sites;++i) data[output+i]={2,0};
        return data;
    }
    Ledger book{opening()};
    std::vector<TicketId> tickets=std::vector<TicketId>(people);
    std::vector<Event> keys;
    std::vector<Instruction> commands;
    std::vector<Transfer> transfers;
    void add(Tick t,U32 phase,U32 id,Instruction op) {
        keys.push_back({t,phase,id,0,static_cast<U32>(commands.size())});
        commands.push_back(op);
    }
    void submit() {
        if (keys.empty()) return;
        for (auto r:book.apply(keys,commands,transfers)) {
            require(r.accepted(),"rejected work transfer");
            if (r.key.phase==0) tickets[r.key.source]=r.ticket;
            if (r.key.phase==2) {
                require(tickets[r.key.source]==r.ticket,"misdelivered input");
                tickets[r.key.source]=0;
            }
        }
        keys.clear();commands.clear();transfers.clear();
    }
    void deliver(Tick t,const Crossing& city,U32 before,std::span<const Arrival> arrived) {
        for (auto i=before;i<city.sent;++i) {
            auto pos=static_cast<U32>(transfers.size());
            transfers.push_back({source,station(city,i)+1,1});
            add(t,0,i,{Operation::reserve,0,{pos,pos+1}});
        }
        submit();
        for (auto i=before;i<city.sent;++i) add(t,1,i,{Operation::send,tickets[i]});
        for (const auto& a:arrived) {
            auto id=static_cast<U32>(a.id);
            add(t,2,id,{Operation::receive,tickets[id]});
        }
        submit();
        require(book.outstanding()==city.transport.counts().total() &&
                book.balance(source).account.stock==people-city.sent,"unmatched dispatch");
    }
    void finish(Tick t,Counts produced) {
        for (U32 i=0;i<sites;++i) if (produced[i]) {
            auto pos=static_cast<U32>(transfers.size());
            transfers.push_back({1+i,spent,produced[i]});
            transfers.push_back({quota,output+i,produced[i]});
            add(t,3,i,{Operation::settle,0,{pos,pos+2}});
        }
        submit();
    }
    void audit(const Report& log) const {
        require(book.audit() && !book.outstanding(),"open production claims");
        U64 made=0;
        for (U32 i=0;i<sites;++i) {
            made+=log.complete[i];
            require(book.balance(output+i).account.stock==log.complete[i] &&
                    book.balance(1+i).account.stock==log.pending[i]+log.late[i],"stock mismatch");
        }
        require(book.balance(spent).account.stock==made &&
                book.balance(quota).account.stock==people-made,"missing raw or final units");
    }
};

struct Ordered {
    U32 id,site;
    Meter meter;
    auto key() const {return std::tuple{site,meter.value,meter.target,meter.rate};}
};
struct Pool {
    Meters meters;
    struct Batch { U32 begin,end; };
    std::vector<Batch> ranges;
    std::vector<U32> members;
    std::vector<MeterEdit> edits;
    bool individual=false;
    explicit Pool(Tick t,bool separate):meters({},t),individual(separate) {}
    // Only genuinely equal rows can share a meter. The member list stays
    // authoritative for attribution. Different future rates require a split
    // at the boundary where that new information becomes available.
    void insert(std::vector<Ordered>& input) {
        if (input.empty()) return;
        if (!individual)
            std::sort(input.begin(),input.end(),[](const auto& a,const auto& b) {
                if (a.key()!=b.key()) return a.key()<b.key();
                return a.id<b.id;
            });
        edits.clear();
        for (std::size_t i=0;i<input.size();++i) {
            const auto& item=input[i];
            if (!i || individual || item.key()!=input[i-1].key()) {
                const auto first=static_cast<U32>(members.size());
                edits.push_back({static_cast<U32>(ranges.size()),{},item.meter});
                ranges.push_back({first,first});
            }
            ++ranges.back().end;
            members.push_back(item.id);
        }
        meters.grow(static_cast<U32>(ranges.size()));
        require(meters.apply(edits),"job creation rejected");
    }
    void regroup(Tick t,bool separate,const Report& report) {
        std::vector<Ordered> staging;
        staging.reserve(members.size());
        for (U32 i=0;i<ranges.size();++i) {
            const auto state=meters.at(i);
            if (!state.rate) continue;
            for (U32 j=ranges[i].begin;j<ranges[i].end;++j) {
                const auto id=members[j];
                const auto& job=report.jobs[id];
                require(job.finish==UINT64_MAX && job.goal==state.target,"bad cohort");
                staging.push_back({id,job.site,{state.value,state.target,speed(id,t)}});
            }
        }
        Pool candidate(t,separate);
        candidate.insert(staging);
        // Check every active id in the staged partition before swapping.
        for (U32 i=0;i<candidate.ranges.size();++i)
            for (U32 j=candidate.ranges[i].begin;j<candidate.ranges[i].end;++j)
                require(candidate.members[j]==staging[j].id &&
                        candidate.meters.at(i)==staging[j].meter,"invalid handoff");
        *this=std::move(candidate);
    }
};

// Independent one-unit-at-a-time clock for all 40,000 identities. It
// does not use Meters, the group mapping or the precomputed completion time.
void verify(Report& log,const Crossing& city) {
    for (U32 id=0;id<people;++id) {
        const auto& j=log.jobs[id];
        require(j.arrival==city.local[id].finish && j.site==station(city,id),"bad arrival");
        Tick finish=UINT64_MAX;
        U32 units=0;
        for (Tick t=j.arrival;t<stop_at;++t) {
            units=std::min(j.goal,units+speed(id,t));
            if (units==j.goal) {finish=t+1; break;}
        }
        require(j.finish==finish && j.work==units,"job clock diverged");
        if (j.arrival>=stop_at) ++log.late[j.site];
        else if (j.finish==UINT64_MAX) ++log.pending[j.site];
        else ++log.complete[j.site];
        log.work+=units;
        log.digest=mix64(log.digest+draw(19,id,j.finish,j.work)+j.arrival);
    }
}
U32 sum(Counts values) {
    U32 total=0;
    for (auto n:values) total+=n;
    return total;
}

Report run(bool closed,U32 ferry,U32 mode) {
    Report log;
    Accounts stock;
    Crossing city(42);
    city.ferry(ferry);
    Pool stages(0,mode==0);
    Samples elapsed,transitions;
    U64 hits=0,peak=0,pre=0,expanded=0,merged=0;
    std::vector<Ordered> buffer;
    for (Tick t=0;t<600;++t) {
        Stopwatch step;
        const auto from=city.sent;
        auto arrived=city.step(closed);
        stock.deliver(t,city,from,arrived);
        if (t<=stop_at) {
            Counts made{};
            for (auto hit:stages.meters.advance(t)) {
                ++hits;
                const auto range=stages.ranges[hit.id];
                for (U32 i=range.begin;i<range.end;++i) {
                    auto& j=log.jobs[stages.members[i]];
                    require(j.finish==UINT64_MAX && j.goal==hit.target,"duplicate completion");
                    j.finish=t;
                    j.work=j.goal;
                    ++made[j.site];
                }
            }
            stock.finish(t,made);
        }
        if (t==slow_at || t==normal_at || (mode==2 && (t==expand_at || t==merge_at))) {
            Stopwatch handoff;
            stages.regroup(t,mode==0 || (mode==2 && t>=expand_at && t<merge_at),log);
            transitions.add(handoff.ms());
        }
        buffer.clear();
        for (const auto& a:arrived) {
            auto id=static_cast<U32>(a.id);
            auto& j=log.jobs[id];
            require(j.arrival==UINT64_MAX,"duplicate delivery");
            j.site=station(city,id);
            j.arrival=t;
            j.goal=173+13*j.site;
            if (t<stop_at) buffer.push_back({id,j.site,{0,j.goal,speed(id,t)}});
        }
        stages.insert(buffer);
        auto active=stages.meters.active();
        peak=std::max(peak,static_cast<U64>(active));
        if (t==expand_at-1) pre=active;
        if (t==expand_at) expanded=active;
        if (t==merge_at) merged=active;
        if (t==stop_at) {
            for (U32 i=0;i<stages.ranges.size();++i) {
                const auto m=stages.meters.at(i);
                if (!m.rate) continue;
                for (U32 j=stages.ranges[i].begin;j<stages.ranges[i].end;++j)
                    log.jobs[stages.members[j]].work=static_cast<U32>(m.value);
            }
        }
        elapsed.add(step.ms());
    }
    require(city.delivered==people,"late input beyond cutoff");
    verify(log,city);
    stock.audit(log);
    if (mode==2) require(expanded>pre,"no individual expansion");
    std::cout<<"closed="<<closed<<" ferry="<<ferry<<" model="<<mode<<" completed="<<sum(log.complete)
             <<" unfinished="<<sum(log.pending)<<" after_shift="<<sum(log.late)
             <<" work="<<log.work<<" hits="<<hits<<" peak_meters="<<peak
             <<" meters_147="<<pre<<" meters_148="<<expanded<<" meters_302="<<merged
             <<" digest="<<log.digest<<'\n';
    elapsed.print("travel_delivery_and_work");
    transitions.print("repartition");
    return log;
}
} // namespace
int main() try {
    std::cout<<"identities=40000 shift_end=380 slow=205..264 model_0=individual "
                "model_1=cohorts model_2=expand_at_148_merge_at_302\n";
    for (U32 ferry:{0u,2u}) {
        U32 open=0;
        for (bool closed:{false,true}) {
            auto baseline=run(closed,ferry,0);
            require(run(closed,ferry,1)==baseline,"cohort divergence");
            require(run(closed,ferry,2)==baseline,"resolution handoff divergence");
            auto completed=sum(baseline.complete);
            if (!closed) open=completed;
            else {
                require(open>completed,"closure did not affect production");
                std::cout<<"ferry="<<ferry<<" lost_output="<<open-completed<<'\n';
            }
        }
    }
    memory();
    std::cout<<"verified_per_person=480000 result=PASS\n";
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
