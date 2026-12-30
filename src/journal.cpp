#include <meridian/journal.hpp>
#include <tuple>
#include <utility>

namespace meridian {
namespace {
constexpr std::uint32_t marker = 0x4a4e4c01;
}

Journal::Journal(ArchiveId base) : base_(base), end_(base.info.tick) {}
bool Journal::commit(Tick until, std::span<const Event> batch) {
    if (until < end_ || batch.size() > UINT32_MAX-events_.size()) return false;
    const auto key = [](const Event& e) {
        return std::tie(e.tick,e.phase,e.source,e.sequence);
    };
    for (std::size_t i = 0; i < batch.size(); ++i) {
        const auto& e = batch[i];
        if (e.tick < end_ || e.tick >= until || (i && key(e) <= key(batch[i-1]))) return false;
    }
    if (!batch.empty()) events_.insert(events_.end(),batch.begin(),batch.end());
    end_ = until;
    return true;
}
void Journal::write(ArchiveWriter& out) const {
    if (out.info()!=header()) throw ArchiveError("journal header mismatch");
    out.begin({marker,1,12});
    out.integer(base_.info.tick);
    out.integer(base_.checksum);
    out.end();
    write_events(out,marker+1,events_);
}
Journal Journal::read(ArchiveReader& in, ArchiveId expected, Tick max_ticks,
                      std::uint32_t max_commands) {
    const auto info = in.info();
    if (info.schema!=expected.info.schema || info.content!=expected.info.content ||
        info.tick < expected.info.tick || info.tick-expected.info.tick > max_ticks ||
        in.expect(marker).bytes!=12) throw ArchiveError("journal scope mismatch");
    const auto tick = in.integer<Tick>();
    const auto checksum = in.integer<std::uint32_t>();
    in.end();
    if (tick!=expected.info.tick || checksum!=expected.checksum)
        throw ArchiveError("journal does not match verified base");
    auto events = read_events(in,marker+1,max_commands);
    in.finish();
    if (!events.empty() && (events.front().tick < tick || events.back().tick >= info.tick))
        throw ArchiveError("command outside journal interval");
    Journal result(expected);
    result.events_ = std::move(events);
    result.end_ = info.tick;
    return result;
}

bool AsyncSaver::submit(std::filesystem::path path, SaveInfo info, Produce produce, WriteOptions options) {
    if (pending()) return false;
    if (!produce) throw std::invalid_argument("missing snapshot producer");
    result_ = std::async(std::launch::async,
        [path=std::move(path),info,fn=std::move(produce),tuning=std::move(options)]() mutable {
        // Some implementations retain the async closure in the future
        // until get(). Retire its page handles here, including on failure.
        Produce local;
        local.swap(fn);
        auto settings=std::exchange(tuning,WriteOptions{});
        return save_atomic(path,info,local,std::move(settings));
    });
    return true;
}
bool AsyncSaver::pending() const noexcept { return result_.valid(); }
bool AsyncSaver::ready() const {
    return pending() && result_.wait_for(std::chrono::seconds(0))==std::future_status::ready;
}
ArchiveId AsyncSaver::join() {
    if (!pending()) throw std::logic_error("no pending save");
    return result_.get();
}
} // namespace meridian
