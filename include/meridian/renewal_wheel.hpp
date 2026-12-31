#pragma once
#include <meridian/time.hpp>
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <type_traits>
#include <span>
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
    Tick now_;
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
        target.append(id);
        present_[id]=1;
        ++count_;
        return true;
    }
    // The last incoming run is already sorted. It typically consists of
    // almost the entire bucket. Sort just the prefix and merge once.
    std::span<const U32> due() {
        auto& b=bucket(now_);
        auto& ids=b.ids;
        sorted_=b.split;
        if (b.split) {
            scratch_.clear();
            scratch_.reserve(ids.size());
            const auto cut=ids.begin()+b.split;
            std::sort(ids.begin(),cut);
            std::merge(ids.begin(),cut,cut,ids.end(),std::back_inserter(scratch_));
            ids.swap(scratch_);
            b.split=0;
        }
        return ids;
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
        ++now_;
        return true;
    }
    template<class Visit> void each(Visit visit) const {
        for (U32 d=0;d<length && d<UINT64_MAX-now_;++d)
            for (auto id:slots_[(now_+d)%length].ids) visit(id,now_+d);
    }
};
} // namespace meridian
