#pragma once
#include <meridian/runtime.hpp>
#include <array>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

namespace meridian {
// Scratch storage for a forward-only producer -> consumer edge. One
// writer, any number of readers after the producer's synchronous return.
// Declare a direct after/before edge on both ordinary and windowed paths.
// Append one possibly empty slice per logical tick. Copies the records,
// so borrowing a solver's transient results never extends their lifetime.
// Refill after every resume. No cursor or capacity is authoritative.
template<class T>
class WindowStream {
    Tick first_{},next_{},end_{};
    std::weak_ptr<void> lifetime_;
    std::uint64_t dispatch_{};
    SystemId producer_{};
    std::vector<T> values_;
    std::array<std::size_t,Runtime::max_window+1> offsets_{};
public:
    // Bind on the producer's dispatcher. Worker tasks may then populate
    // distinct streams without borrowing the callback view.
    void begin(const StepView& producer) {
        const Tick first=producer.tick(),end=producer.end();
        if (end<=first || end-first>Runtime::max_window)
            throw std::invalid_argument("invalid stream range");
        lifetime_=producer.lifetime_;
        dispatch_=producer.dispatch_id();
        producer_=producer.system();
        values_.clear();
        first_=next_=first;
        end_=end;
        offsets_[0]=0;
    }
    void append(Tick at,std::span<const T> records={}) {
        if (at!=next_ || at>=end_) throw std::logic_error("stream tick out of sequence");
        if (!records.empty()) values_.insert(values_.end(),records.begin(),records.end());
        offsets_[++next_-first_]=values_.size();
    }
    [[nodiscard]] std::span<const T> read(const StepView& view) const {
        const auto t=view.tick();
        if (t<first_ || t>=end_ || next_!=end_ || view.end()!=t+1 ||
            view.dispatch_id()!=dispatch_ || lifetime_.owner_before(view.lifetime_) ||
            view.lifetime_.owner_before(lifetime_) || !view.consumes(producer_))
            throw std::logic_error("unpublished or stale stream");
        const auto i=t-first_;
        return std::span<const T>{values_}.subspan(offsets_[i],offsets_[i+1]-offsets_[i]);
    }
};
} // namespace meridian
