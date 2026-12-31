#pragma once

#include "replay_check.hpp"
#include "ss_options.hpp"
#include "temporal.hpp"
#include <ostream>

namespace lab::bench {
// For spans beyond the performance trial only. The same canonical writer
// feeds its normal archive CRC, including every payload, header and future
// command. Keep byte counts without writing 18 multi-GiB files.
struct CountBytes final : std::streambuf {
    U64 bytes{};
    std::streamsize xsputn(const char*,std::streamsize n) override {
        bytes+=static_cast<U64>(n);
        return n;
    }
    int_type overflow(int_type c) override {
        if (!traits_type::eq_int_type(c,traits_type::eof())) ++bytes;
        return traits_type::not_eof(c);
    }
};
struct ArchiveStamp {
    U64 bytes;
    U32 crc;
    bool operator==(const ArchiveStamp&) const=default;
};
inline ArchiveStamp archive_stamp(const Scenario& world) {
    CountBytes bytes;
    std::ostream sink(&bytes);
    ArchiveWriter writer(sink,world.header());
    world.save(writer);
    writer.finish();
    return {bytes.bytes,writer.identity().checksum};
}
inline void history_segment(const Scenario& world) {
    Stopwatch watch;
    const auto at=world.calendar.now();
    const auto span=archive_stamp(world);
    U64 cities=0,freight=0;
    for (const auto& c:world.cities) {
        cities=mix64(cities+c.digest+mix64(c.wait_total)+c.hops+c.delivered);
        if (c.back) cities=mix64(cities+c.back->digest+mix64(c.back->wait)+c.back->hops+c.back->arrived);
    }
    for (const auto& f:world.freight) freight=mix64(freight+f.checksum+mix64(f.received));
    const auto& villages=*world.settlements;
    const auto& t=villages.totals();
    world.districts->check();
    require(villages.now()==at && t.sent==t.arrived+villages.active().total(),"history conservation");
    std::cout<<"history_end="<<at<<" history_bytes="<<span.bytes<<" history_crc="<<span.crc
             <<" cities="<<cities<<" freight="<<freight<<" jobs="<<world.workshops->signature()
             <<" region="<<world.districts->signature()<<" villages="<<t.digest
             <<" sent="<<t.sent<<" arrived="<<t.arrived<<" active="<<villages.active().total()
             <<" future="<<world.calendar.size()<<" history_ms="<<watch.ms()<<std::endl;
}

// Disposable fork. The uninterrupted instance retains its caches and
// methods. The reader starts without them, with a single dense dispatcher.
// Check every event after restart, then discard both copies. The timed
// run reloads at the original boundary, never the end of this witness.
inline void after_reload(Scenario& original,Scenario& reader,Temporal options) {
    Stopwatch verify;
    const auto first=original.calendar.now(),end=first+std::min<Tick>(64,original.horizon()-first);
    const bool grouped=options.enabled(Temporal::windows);
    Execution fork(4,2,true,options.enabled(Temporal::split),options.enabled(Temporal::flows),
                   options.enabled(Temporal::lending));
    Executor serial(1);
    proof::Difference diff;
    diff.checkpoint=first;
    proof::StepLog expected;
    std::vector<proof::StepLog> actual(static_cast<std::size_t>(end-first));
    U64 admissions=0,arrivals=0,completions=0,calls=0;
    for (auto at=first;at<end;) {
        const auto limit=std::min<Tick>(end-at,options.width);
        Tick moved=1;
        if (grouped) moved=fork.runtime->window(original,limit,nullptr,actual).steps;
        else fork.step(original,nullptr,&actual.front());
        ++calls;
        require(moved && moved<=limit,"history fork drift");
        for (Tick i=0;i<moved;++i) {
            diff.tick=at+i;
            reader.step(serial,nullptr,&expected);
            diff.events(expected,actual[i]);
            auto count=[&](const proof::TrafficLog& t) {
                admissions+=t.admissions.size();
                arrivals+=t.arrivals.size();
            };
            count(expected.region);
            for (const auto& city:expected.cities) count(city);
            for (const auto& wake:expected.wakes) count(wake);
            completions+=expected.work.hits.size();
        }
        diff.boundary(reader,original,false);
        at+=moved;
    }
    const auto state=archive_stamp(original);
    require(state==archive_stamp(reader),"history fork archive divergence");
    std::cout<<"history_restart="<<first<<" compared_steps="<<end-first<<" commits="<<calls
             <<" uninterrupted_lanes=4 restored_lanes=1 admissions="<<admissions<<" arrivals="<<arrivals
             <<" completions="<<completions<<" post_bytes="<<state.bytes<<" post_crc="<<state.crc
             <<" differences=0 check_ms="<<verify.ms()<<std::endl;
}
} // namespace lab::bench
