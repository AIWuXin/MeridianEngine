// Place the same short schedule at several absolute times. A traveller
// remains on a ferry while service is suspended and a checkpoint is made.
// Only the host knows which clocks jointly bound the next safe jump.
#include <meridian/codec.hpp>
#include <meridian/meters.hpp>
#include <algorithm>
#include <array>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using namespace meridian;
void check(bool ok) {
    if (!ok) throw std::runtime_error("cross-boundary replay mismatch");
}
constexpr unsigned depart=1,reopen=2;
struct Trace {
    std::vector<Tick> hits;
    std::vector<Arrival> arrivals;
    bool operator==(const Trace&) const = default;
};
struct Harbour {
    Calendar events;
    Transit boats{2,{{0,1,{5,1}}}};
    Meters work;

    explicit Harbour(Tick start):events(start,8),
        work(std::array{Meter{0,32,3},Meter{0,50,2}},start) {
        check(boats.skip_to(start));
        boats.set_timetable({{{0,16,{14}}}});
        check(events.push({start+1,0,0,0,depart}));
        check(events.push({start+19,0,0,1,reopen}));
    }
    // Before handling operations at t, integrate work over [previous,t).
    // The crossing time of a passenger already aboard was fixed on entry.
    void settle(Tick t,Trace& trace) {
        if (t==work.now()) return;
        for (auto hit:work.advance(t)) {
            trace.hits.push_back(t);
            if (hit.id==0) boats.change(0,{8,0});
        }
    }
    unsigned run(Tick end,bool sparse,Trace& trace) {
        unsigned steps=0;
        std::vector<Event> todo;
        while (events.now()<end) {
            const Tick t=sparse?std::min({end,events.next_deadline(),boats.next_action(),
                                          work.next().value_or(UINT64_MAX)}):events.now();
            check(events.skip_to(t) && boats.skip_to(t));
            settle(t,trace);
            if (t==end) break;
            check(events.pop(todo));
            for (const auto& e:todo) {
                if (e.payload==depart) {
                    check(boats.submit({1,0,1}) && boats.submit({2,0,1}));
                } else {
                    check(e.payload==reopen);
                    boats.change(0,{8,1});
                }
            }
            for (auto row:boats.step()) trace.arrivals.push_back(row);
            ++steps;
        }
        settle(end,trace);
        check(events.now()==end && boats.now()==end && work.now()==end);
        return steps;
    }
    std::string save() const {
        std::ostringstream bytes(std::ios::binary);
        ArchiveWriter out(bytes,{1,79,events.now()},ArchivePacking::compact);
        write_events(out,1,events.snapshot());
        write_transit(out,2,boats.snapshot());
        work.write(out,3);
        out.finish();
        return bytes.str();
    }
    static Harbour load(const std::string& bytes,Tick expected) {
        std::istringstream disk(bytes,std::ios::binary);
        ArchiveReader in(disk,{4096,3});
        check(in.info()==SaveInfo{1,79,expected});
        auto commands=read_events(in,1,2);
        auto crossing=read_transit(in,2,{2,1,2,1});
        auto production=Meters::read(in,3,2);
        in.finish();
        check(crossing.now==expected && production.now()==expected);
        Harbour candidate(0);
        check(candidate.events.restore(expected,commands));
        check(candidate.boats.restore(std::move(crossing)));
        candidate.work=std::move(production);
        return candidate;
    }
};
void example(Tick boundary) {
    const Tick start=boundary-12,end=boundary+24;
    Harbour dense(start);
    Trace expected;
    check(dense.run(end,false,expected)==36);
    check(expected.hits==std::vector<Tick>{boundary-1,boundary+13});
    check(expected.arrivals==std::vector<Arrival>{
        {1,start+1,boundary+3,9,1},{2,start+1,boundary+22,25,1}});
    Trace actual;
    unsigned steps=0;
    std::string bytes;
    {
        Harbour before(start);
        steps=before.run(boundary,true,actual);
        const auto n=before.boats.counts();
        check(n.moving==1 && n.blocked==1 && n.total()==2);
        bytes=before.save();
    }
    auto after=Harbour::load(bytes,boundary);
    check(after.save()==bytes);
    steps+=after.run(end,true,actual);
    check(steps<36 && actual==expected && after.save()==dense.save());
    std::cout<<"boundary="<<boundary<<" active="<<steps<<" dense=36"
             <<" arrived="<<actual.arrivals[0].finish<<','<<actual.arrivals[1].finish<<'\n';
}
}
int main() {
    // All offsets are multiples of the service period. No wall time or
    // floating-point time appears in the schedule or the checkpoint.
    for (Tick boundary:{Tick{32},Tick{1}<<32,Tick{1}<<53,Tick{1}<<63}) example(boundary);
}
