#pragma once
#include <meridian/time.hpp>
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <type_traits>
#include <span>
#include <stdexcept>
#include <vector>

namespace meridian {
struct Renewal { Tick next; };
// One outstanding wake per dense id, no payload or cancellation. The
// maximum delay is inclusive. Renew the entire due batch in ascending id
// order. Use Calendar if keys, cancellations or unbounded times are needed.
// A borrowed due() span expires on the next mutation. WorkItem::next is
// an absolute Tick. No placement-specific rules enter this container.
template<std::uint32_t MaxDelay,class WorkItem=Renewal>
class RenewalWheel {
    using U32=std::uint32_t;
    static_assert(std::is_same_v<decltype(WorkItem::next),Tick>);
    static constexpr U32 length=MaxDelay+1;
    static_assert(length>1);
    struct Bucket {
        std::vector<U32> ids;
        U32 split{},incoming{};
        void append(U32 id) {
            if (!ids.empty() && ids.back()>id) split=static_cast<U32>(ids.size());
            ids.push_back(id);
        }
    };
public:
    struct Wake {Tick at;U32 id;};
private:
    Tick now_,window_end_{};
    std::vector<Wake> pending_;
    U32 count_{},sorted_{};
    std::vector<std::uint8_t> present_;
    std::vector<Bucket> slots_;
    std::vector<U32> scratch_,spare_,touched_;
    Bucket& bucket(Tick at) noexcept {return slots_[at%length];}
    // Allocate everything before changing the membership of any bucket.
    // Recycle a large backing store across successive peak buckets, while
    // allowing the numerous small, far-future lists to keep their capacity.
    void prepare() {
        for (auto index:touched_) {
            auto& b=slots_[index];
            auto& ids=b.ids;
            const auto need=ids.size()+b.incoming;
            if (need<=ids.capacity()) continue;
            if (need>128 && need<=spare_.capacity()) {
                spare_.assign(ids.begin(),ids.end());
                spare_.swap(ids);
                spare_.clear();
            } else ids.reserve(std::max(need,ids.capacity()+ids.capacity()/2));
        }
    }
    void clear_counts() noexcept {
        for (auto index:touched_) slots_[index].incoming=0;
        touched_.clear();
    }
public:
    RenewalWheel(Tick start,U32 extent):now_(start),present_(extent),slots_(length) {
        touched_.reserve(std::min(length,extent));
    }
    Tick now() const noexcept {return now_;}
    U32 size() const noexcept {return count_;}
    U32 reordered() const noexcept {return sorted_;}
    bool push(U32 id,Tick at) {
        if (id>=present_.size() || present_[id] || at==UINT64_MAX ||
            at<now_ || at-now_>MaxDelay) return false;
        auto& target=bucket(at);
        if (target.ids.size()==target.ids.capacity())
            target.ids.reserve(std::max<std::size_t>(4,2*target.ids.capacity()));
        window_end_=0;
        target.append(id);
        present_[id]=1;
        ++count_;
        return true;
    }
private:
    // The last incoming run is already sorted. It typically consists of
    // almost the entire bucket. Sort just the prefix and merge once.
    void order(Bucket& b) {
        auto& ids=b.ids;
        if (b.split) {
            scratch_.clear();
            scratch_.reserve(ids.size());
            const auto cut=ids.begin()+b.split;
            std::sort(ids.begin(),cut);
            std::merge(ids.begin(),cut,cut,ids.end(),std::back_inserter(scratch_));
            ids.swap(scratch_);
            b.split=0;
        }
    }
public:
    std::span<const U32> due() {
        auto& b=bucket(now_);
        sorted_=b.split;
        order(b);
        return b.ids;
    }
    // Collect the first appointment for each independent id in [now,end).
    // The owner must handle any further renewals before end in its own
    // simulation, in chronological order for that id. No current member
    // may depend on another member's intermediate writes. Use due()/renew()
    // for coupled work. The returned span is ordered by (at,id) and expires
    // on mutation or another collection.
    std::span<const Wake> due_until(Tick end) {
        if (end<=now_ || end-now_>length) throw std::out_of_range("renewal horizon");
        window_end_=0;
        pending_.clear();
        sorted_=0;
        for (Tick at=now_;at<end;++at) {
            auto& b=bucket(at);
            sorted_+=b.split;
            order(b);
            for (auto id:b.ids) pending_.push_back({at,id});
        }
        window_end_=end;
        return pending_;
    }
    // next[k] is the first still pending appointment at or after end. The
    // latest legal issue time is end-1, with the usual inclusive MaxDelay.
    // An invalid batch leaves the clock and all memberships unchanged.
    bool renew_until(Tick end,std::span<const WorkItem> next) {
        if (!window_end_ || window_end_!=end || next.size()!=pending_.size()) return false;
        for (const auto& item:next) {
            const auto at=item.next;
            if (at<end || at==UINT64_MAX || at-end>=MaxDelay) {
                clear_counts();
                return false;
            }
            const auto index=static_cast<U32>(at%length);
            if (!slots_[index].incoming++) touched_.push_back(index);
        }
        try {prepare();}
        catch (...) {clear_counts();throw;}
        clear_counts();
        // A future appointment can wrap into any bucket being consumed.
        // Clear the whole prefix before installing even the first result.
        for (Tick at=now_;at<end;++at) {
            auto& b=bucket(at);
            b.ids.clear();
            b.split=0;
        }
        for (std::size_t k=0;k<next.size();++k) bucket(next[k].next).append(pending_[k].id);
        now_=end;
        window_end_=0;
        return true;
    }
    // next[k] corresponds to due()[k]. On invalid input neither the
    // clock nor any reservation changes. An empty bucket costs one tick.
    bool renew(std::span<const WorkItem> next) {
        auto& current=bucket(now_);
        if (now_==UINT64_MAX || current.split || next.size()!=current.ids.size()) return false;
        for (const auto& work:next) {
            const auto t=work.next;
            if (t<=now_ || t==UINT64_MAX || t-now_>MaxDelay) {
                clear_counts();
                return false;
            }
            const auto index=static_cast<U32>(t%length);
            if (!slots_[index].incoming++) touched_.push_back(index);
        }
        try {prepare();}
        catch (...) {clear_counts();throw;}
        clear_counts();
        for (std::size_t k=0;k<next.size();++k)
            bucket(next[k].next).append(current.ids[k]);
        current.ids.clear();
        if (current.ids.capacity()>128) {
            if (current.ids.capacity()>spare_.capacity()) current.ids.swap(spare_);
            if (current.ids.capacity()>128) std::vector<U32>{}.swap(current.ids);
        }
        window_end_=0;
        ++now_;
        return true;
    }
    template<class Visit> void each(Visit visit) const {
        for (U32 d=0;d<length && d<UINT64_MAX-now_;++d)
            for (auto id:slots_[(now_+d)%length].ids) visit(id,now_+d);
    }
};
} // namespace meridian
