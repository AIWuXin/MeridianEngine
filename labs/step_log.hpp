#pragma once

#include <meridian/accrual.hpp>
#include <meridian/ledger.hpp>
#include <meridian/meters.hpp>
#include <meridian/transit.hpp>
#include <thread>
#include <vector>

namespace lab::proof {
using namespace meridian;

// Select late blocks by logical id alone. A yield is a scheduling hint.
// No result, timestamp or worker identity feeds back into the simulation.
inline void perturb(Tick tick,std::uint32_t block) {
    const auto key=draw(47893,block,11,tick);
    if ((key&31)==0) for (unsigned i=0;i<1+((key>>8)&3);++i) std::this_thread::yield();
}

// Optional, one logical step only. These are copies, never borrowed solver
// spans. A worker writes one preassigned city or wake slot. The owner reads
// them in semantic order after all the producers have finished.
struct TrafficLog {
    std::vector<Request> requests;
    std::vector<Admission> admissions;
    std::vector<Arrival> arrivals;
    void reset() {
        requests.clear();
        admissions.clear();
        arrivals.clear();
    }
    bool empty() const {return requests.empty() && admissions.empty() && arrivals.empty();}
    bool operator==(const TrafficLog&) const=default;
};
struct Wake : TrafficLog {
    std::uint32_t place{};
};
struct Manifest : TrafficLog {
    std::vector<Transfer> transfers;
    std::vector<Receipt> receipts;
    void reset() {
        TrafficLog::reset();
        transfers.clear();
        receipts.clear();
    }
};
struct Production {
    std::vector<MeterHit> hits;
    std::vector<MeterEdit> joins;
};
struct StepLog {
    bool delay=false;
    std::vector<Manifest> cities;
    Manifest region;
    std::vector<Move> moves;
    std::vector<Increment> credits;
    Production work;
    std::vector<Wake> wakes;
};
} // namespace lab::proof
