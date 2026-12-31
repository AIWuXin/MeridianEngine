#pragma once
#include "window_receipts.hpp"
#include <meridian/window_stream.hpp>

namespace lab {
// Own one immutable arrival stream per city, from the end of the traffic
// barrier until all meter intervals have consumed their respective slice.
// Only the job system writes 'known'. It never reads a future completion
// from Crossing::local even if the city has reached the end of the range.
class CityStreams {
    struct Lane {
        WindowStream<Arrival> stream;
        U64 skipped{};
    };
    std::vector<Lane> lanes_;
    std::vector<Tick> known_;
    U64 skipped_{},arrived_{},calls_{};
public:
    void attach(const Scenario& s) {
        lanes_.resize(s.cities.size());
        if (!s.workshops) {known_.clear();return;}
        known_.resize(s.cities.size()*Crossing::requests);
        for (U32 i=0;i<s.cities.size();++i) {
            const auto& c=s.cities[i];
            for (U32 id=0;id<Crossing::requests;++id)
                known_[i*Crossing::requests+id]=c.local[id].finish;
        }
    }
    void produce(Scenario& s,const StepView& view,std::span<const Event> input,proof::StepLog* log,
                 WindowReceipts* receipts,Scenario::Trace* trace) {
        const auto first=view.tick(),end=view.end();
        const auto count=static_cast<U32>(lanes_.size());
        require(count==s.cities.size() && (input.empty() || first+1==end),"invalid traffic interval");
        if (log) for (Tick i=0;i<end-first;++i) log[i].cities.resize(count);
        for (auto& lane:lanes_) lane.stream.begin(view);
        auto advance=[&](U32,Range part) {
            for (U32 i=part.begin;i<part.end;++i) {
                if (trace) trace->lane[i].enter=trace->watch.ms();
                auto& lane=lanes_[i];
                lane.skipped=0;
                auto& c=s.cities[i];
                require(c.transport.now()==first,"city stream drift");
                for (const auto& e:input) if (e.source==i) c.edit(e.payload!=0);
                // Reopen, return, reset and edit ticks force a single
                // ordinary interval. In between, only a fully drained
                // network with no remaining requests can move silently.
                const auto phase=first%Crossing::cycle;
                const bool finished=c.sent==Crossing::requests && c.delivered==c.sent &&
                    (!c.back || phase<Crossing::return_at || c.back->arrived==Crossing::requests);
                const bool skip=end-first>1 && finished && !c.transport.counts().total() &&
                    c.transport.skip_to(end);
                if (skip) lane.skipped=end-first;
                for (Tick t=first;t<end;++t) {
                    if (log && log[t-first].delay) proof::perturb(t,i);
                    auto* row=log?&log[t-first].cities[i]:nullptr;
                    if (row) row->reset();
                    if (skip) {
                        lane.stream.append(t);
                        if (receipts) receipts->collect(s,i,t);
                        continue;
                    }
                    const auto from=c.sent;
                    const auto arrivals=c.step(false,UINT32_MAX,nullptr,{},row);
                    if (!s.freight.empty()) s.freight[i].step(c,from,arrivals,row);
                    lane.stream.append(t,arrivals);
                    if (receipts) receipts->collect(s,i,t);
                }
                if (trace) trace->lane[i].settled=trace->watch.ms();
            }
        };
        if (end-first>1 || first%Crossing::cycle<1000) view.workers().run(count,1,advance);
        else advance(0,{0,count});
        ++calls_;
        for (const auto& lane:lanes_) skipped_+=lane.skipped;
    }
    void consume(Scenario& s,const StepView& view,proof::StepLog* log) {
        if (!s.workshops) return;
        for (U32 i=0;i<lanes_.size();++i) s.workshops->receive(i,lanes_[i].stream.read(view));
        // An arrival at t cannot contribute to work ending at t+1.
        // Save it in the prefix mirror only after processing that interval.
        s.workshops->step(view.tick()+1,s.cities,nullptr,log?&log->work:nullptr,known_);
        for (U32 i=0;i<lanes_.size();++i) {
            const auto arrived=lanes_[i].stream.read(view);
            arrived_+=arrived.size();
            for (const auto& a:arrived) known_[i*Crossing::requests+a.id]=a.finish;
        }
    }
    void report() const {
        std::cout<<"city_streams="<<calls_<<" skipped_city_ticks="<<skipped_
                 <<" consumed_arrivals="<<arrived_<<'\n';
    }
};
} // namespace lab
