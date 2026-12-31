#pragma once
#include <meridian/runtime.hpp>
#include <stdexcept>

namespace meridian {
// Scratch storage for a forward-only producer -> consumer edge. One
// writer, any number of readers after the producer's synchronous return.
// Append one possibly empty slice per logical tick. Copies the records,
// so borrowing a solver's transient results never extends their lifetime.
// Refill after every resume. No cursor or capacity is authoritative.
template<class T>
class WindowStream {
    Tick first_{},next_{},end_{};
    std::vector<T> values_;
    std::array<std::size_t,Runtime::max_window+1> offsets_{};
public:
    void begin(Tick first,Tick end) {
        if (end<=first || end-first>Runtime::max_window)
            throw std::invalid_argument("invalid stream range");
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
        if (t<first_ || t>=end_ || next_!=end_ || view.end()!=t+1)
            throw std::logic_error("unpublished or stale stream");
        const auto i=t-first_;
        return std::span<const T>{values_}.subspan(offsets_[i],offsets_[i+1]-offsets_[i]);
    }
};
} // namespace meridian
