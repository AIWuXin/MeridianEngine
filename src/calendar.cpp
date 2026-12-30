#include <meridian/calendar.hpp>
#include <algorithm>
#include <stdexcept>
#include <tuple>

namespace meridian {

Calendar::Calendar(Tick at, std::uint32_t horizon) : now_(at), wheel_(horizon) {
    if (!horizon) throw std::invalid_argument("calendar horizon must be positive");
}

namespace {
constexpr std::size_t local_capacity=128;
}

Calendar::Bucket& Calendar::bucket(Tick tick) {
    return tick-now_<wheel_.size()?wheel_[tick%wheel_.size()]:overflow_[tick];
}

void Calendar::recycle(Bucket& empty) noexcept {
    // Never strand a burst-sized output buffer in every wheel slot.
    if (empty.capacity()<=local_capacity) return;
    if (empty.capacity()>spare_.capacity()) empty.swap(spare_);
    Bucket{}.swap(empty);
}

CalendarStorage Calendar::storage() const noexcept {
    std::size_t reserved=0;
    for (const auto& slot:wheel_) reserved+=slot.capacity();
    for (const auto& pair:overflow_) reserved+=pair.second.capacity();
    return {reserved*sizeof(Event),spare_.capacity()*sizeof(Event),sorter_.stats().scratch_bytes};
}

void Calendar::release_idle() noexcept {
    for (auto& slot:wheel_) if (slot.empty()) Bucket{}.swap(slot);
    Bucket{}.swap(spare_);
    sorter_=EventSorter{};
}

bool Calendar::push(std::span<const Event> batch) {
    if (batch.empty()) return true;
    bool single=true;
    const auto first=batch.front().tick;
    for (const auto& e : batch) {
        if (e.tick < now_ || e.tick == UINT64_MAX) return false;
        single&=e.tick==first;
    }
    if (single) {
        auto& slot=bucket(first);
        // Only use a large spare for a comparable run. Otherwise a single
        // far-future event could pin the last million-event burst in RAM.
        if (slot.empty() && batch.size()>local_capacity && batch.size()>slot.capacity() &&
            batch.size()>=spare_.capacity()/4 && spare_.capacity()>slot.capacity())
            slot.swap(spare_);
        if (batch.size()==1) slot.push_back(batch.front());
        else slot.insert(slot.end(),batch.begin(),batch.end());
        count_+=batch.size();
    } else {
        for (const auto& e:batch) {
            bucket(e.tick).push_back(e);
            ++count_;
        }
    }
    return true;
}

bool Calendar::push_owned(std::vector<Event>& batch) {
    if (batch.empty()) return true;
    const auto tick=batch.front().tick;
    if (tick<now_ || tick==UINT64_MAX) return false;
    for (const auto& e:batch) if (e.tick!=tick) return false;
    auto& slot=bucket(tick);
    const auto size=batch.size();
    if (slot.empty()) slot.swap(batch);
    else {
        slot.insert(slot.end(),batch.begin(),batch.end());
        batch.clear();
    }
    count_+=size;
    return true;
}

std::size_t Calendar::cancel(const Event& key) {
    if (key.tick < now_ || key.tick == UINT64_MAX) return 0;
    auto same = [&](const Event& e) {
        return std::tie(key.phase, key.source, key.sequence)
            == std::tie(e.phase, e.source, e.sequence);
    };
    std::size_t removed = 0;
    if (key.tick - now_ < wheel_.size()) {
        auto& slot=wheel_[key.tick%wheel_.size()];
        removed=std::erase_if(slot,same);
        if (slot.empty()) recycle(slot);
    } else if (auto it = overflow_.find(key.tick); it != overflow_.end()) {
        removed = std::erase_if(it->second, same);
        if (it->second.empty()) overflow_.erase(it);
    }
    count_ -= removed;
    return removed;
}

void Calendar::promote() {
    while (!overflow_.empty()) {
        auto it = overflow_.begin();
        if (it->first - now_ >= wheel_.size()) break;
        // At most one live deadline per wheel slot, even after a large skip.
        wheel_[it->first % wheel_.size()].swap(it->second);
        overflow_.erase(it);
    }
}

bool Calendar::pop(std::vector<Event>& output,Executor* workers) {
    if (now_ == UINT64_MAX) throw std::overflow_error("end of calendar");
    output.clear();
    auto& slot = wheel_[now_ % wheel_.size()];
    if (!sorter_.order(slot,workers)) return false;
    if (!slot.empty()) {
        count_-=slot.size();
        output.swap(slot);
        recycle(slot);
    }
    ++now_;
    promote();
    return true;
}

Tick Calendar::next_deadline() const noexcept {
    if (count_ == 0) return UINT64_MAX;
    auto earliest = overflow_.empty() ? UINT64_MAX : overflow_.begin()->first;
    for (const auto& bucket : wheel_)
        if (!bucket.empty()) earliest = std::min(earliest, bucket.front().tick);
    return earliest;
}

bool Calendar::skip_to(Tick at) {
    if (at < now_ || at > next_deadline()) return false;
    now_ = at;
    promote();
    return true;
}

std::vector<Event> Calendar::snapshot() const {
    std::vector<Event> result;
    result.reserve(count_);
    for (auto& slot : wheel_) result.insert(result.end(), slot.begin(), slot.end());
    for (auto& [deadline, slot] : overflow_)
        result.insert(result.end(), slot.begin(), slot.end());
    if (!order_events(result)) throw std::logic_error("duplicate calendar event");
    return result;
}

bool Calendar::restore(Tick at, std::span<const Event> events) {
    std::vector<Event> sorted(events.begin(), events.end());
    if (!order_events(sorted)) return false;
    Calendar next(at, static_cast<std::uint32_t>(wheel_.size()));
    if (!next.push(sorted)) return false;
    *this = std::move(next);
    return true;
}

} // namespace meridian
