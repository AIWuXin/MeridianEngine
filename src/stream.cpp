#include <meridian/stream.hpp>
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <list>
#include <unordered_map>
#include <stdexcept>
#include <thread>
#include <vector>

namespace meridian::planet {
namespace {
// The owner alone handles retention. Move a hit to the ordinary upload
// queue and only put it back on successful completion. Evicted, obsolete
// and failed results therefore have exactly the same publication rules.
class DecodedCache {
    using Bytes=std::vector<std::uint8_t>;
    struct Page { Cell cell; Bytes data; };
    using Entries=std::list<Page>;
    Entries entries_;
    std::unordered_map<std::uint64_t,Entries::iterator> index_;
    DecodedCacheStats stats_{};
public:
    explicit DecodedCache(std::uint64_t capacity) { stats_.capacity=capacity; }
    Bytes take(Cell c) {
        if (!stats_.capacity || !c.level) return {};
        const auto it=index_.find(c.key());
        if (it==index_.end()) {
            ++stats_.misses;
            return {};
        }
        ++stats_.hits;
        auto data=std::move(it->second->data);
        entries_.erase(it->second);
        index_.erase(it);
        return data;
    }
    void publish(Cell c,Bytes data) {
        if (!stats_.capacity || !c.level) return;
        if (entries_.size()==stats_.capacity) {
            ++stats_.replaced;
            index_.erase(entries_.back().cell.key());
            entries_.pop_back();
        }
        entries_.push_front({c,std::move(data)});
        try {
            if (!index_.emplace(c.key(),entries_.begin()).second)
                throw std::logic_error("duplicate decoded page");
        } catch (...) {
            entries_.pop_front();
            throw;
        }
    }
    void invalidate(const TileChanges& changes) {
        if (!changes.ranges()) return;
        for (auto i=entries_.begin();i!=entries_.end();) {
            if (!changes.intersects(i->cell)) {
                ++i;
                continue;
            }
            ++stats_.invalidated;
            index_.erase(i->cell.key());
            i=entries_.erase(i);
        }
    }
    DecodedCacheStats stats(std::uint32_t size) const noexcept {
        auto copy=stats_;
        copy.pages=entries_.size();
        copy.bytes=copy.pages*size;
        return copy;
    }
};
} // namespace

struct TileStream::Impl {
    struct Result {
        TileRequest ticket;
        std::vector<std::uint8_t> bytes;
        std::exception_ptr error;
    };
    Tiles tiles;
    std::uint32_t size,max_pending;
    DecodedCache cache;
    Decode decode;
    std::vector<std::thread> workers;
    mutable std::mutex mutex;
    std::condition_variable cv,ready;
    std::deque<TileRequest> pending;
    std::deque<Result> completed;
    std::size_t running{};
    bool stopping{}, initialized{};

    Impl(TileBudget b,std::uint32_t bytes,std::uint32_t count,Decode d,std::uint64_t memory)
        : tiles(b),size(bytes),max_pending(b.max_pending),cache(bytes?memory/bytes:0),
          decode(std::move(d)) {
        if (!size || !decode || count > 64) throw std::invalid_argument("stream configuration");
        try {
            for (std::uint32_t i = 0; i < count; ++i)
                workers.emplace_back([this] { worker(); });
        } catch (...) { stop(); throw; }
    }
    ~Impl() { stop(); }
    void stop() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        cv.notify_all();
        for (auto& w : workers) w.join();
    }
    Result run(TileRequest ticket) {
        Result result{ticket,{},{}};
        try {
            result.bytes.resize(size);
            decode(ticket.cell,result.bytes);
        } catch (...) { result.error = std::current_exception(); }
        return result;
    }
    void worker() {
        std::unique_lock lock(mutex);
        for (;;) {
            cv.wait(lock,[&] { return stopping || !pending.empty(); });
            if (stopping) return;
            auto ticket = pending.front();
            pending.pop_front();
            ++running;
            lock.unlock();
            auto result = run(ticket);
            lock.lock();
            --running;
            completed.push_back(std::move(result));
            ready.notify_one();
        }
    }
    std::span<const TileRef> update(const Camera& camera, std::uint32_t issue,
                                    std::uint32_t limit, const Upload& upload,std::span<const Camera> path) {
        if (!initialized || !upload) throw std::logic_error("stream not initialized");
        const auto issued = tiles.plan_path(camera,issue,path);
        {
            std::lock_guard lock(mutex);
            std::erase_if(pending,[&](auto& r) { return !tiles.wanted(r); });
            std::erase_if(completed,[&](auto& r) { return !tiles.wanted(r.ticket); });
            const bool asynchronous=!workers.empty();
            bool wake=false;
            for (auto job:issued) {
                if (asynchronous) {
                    auto bytes=cache.take(job.cell);
                    if (!bytes.empty()) {
                        completed.push_back({job,std::move(bytes),{}});
                        continue;
                    }
                }
                wake=true;
                pending.push_back(job);
            }
            if (!path.empty()) {
                std::stable_partition(pending.begin(),pending.end(),
                    [&](auto& job) { return tiles.urgent(job); });
                std::stable_partition(completed.begin(),completed.end(),
                    [&](auto& item) { return tiles.urgent(item.ticket); });
            }
            if (wake && asynchronous) cv.notify_all();
        }
        for (std::uint32_t i = 0; i < limit; ++i) {
            Result r;
            if (workers.empty()) {
                if (pending.empty()) break;
                auto ticket = pending.front();
                pending.pop_front();
                auto data=cache.take(ticket.cell);
                r=data.empty()?run(ticket):Result{ticket,std::move(data),{}};
            } else {
                std::lock_guard lock(mutex);
                if (completed.empty()) break;
                r = std::move(completed.front());
                completed.pop_front();
            }
            if (!tiles.wanted(r.ticket)) continue;
            if (r.error) {
                tiles.fail(r.ticket);
                std::rethrow_exception(r.error);
            }
            if (tiles.complete(r.ticket,[&](std::uint32_t slot) { upload(slot,r.bytes); }))
                cache.publish(r.ticket.cell,std::move(r.bytes));
        }
        return tiles.visible();
    }
};

TileStream::TileStream(TileBudget b,std::uint32_t bytes,std::uint32_t workers,Decode d,
                       std::uint64_t memory)
    : impl_(std::make_unique<Impl>(b,bytes,workers,std::move(d),memory)) {}
TileStream::~TileStream() = default;
void TileStream::roots(const Upload& upload) {
    auto& p = *impl_;
    if (p.initialized || !upload) throw std::logic_error("invalid root upload");
    std::vector<std::uint8_t> data(p.size);
    for (unsigned i = 0; i < 6; ++i) {
        std::fill(data.begin(),data.end(),std::uint8_t{});
        p.decode({static_cast<Face>(i),0,0,0},data);
        upload(i,data);
    }
    p.initialized = true;
}
bool TileStream::prime(const Camera& camera,const Upload& upload) {
    auto& p=*impl_;
    for (;;) {
        const auto previous=p.tiles.stats().loaded;
        const auto view=update(camera,p.max_pending,p.max_pending,upload,&camera);
        const auto current=p.tiles.stats();
        if (current.budget_limited) return false;
        if (!current.fallbacks && std::none_of(view.begin(),view.end(),
                [](const TileRef& ref){return ref.stale || ref.inherited;})) return true;
        if (current.loaded==previous && current.pending && !p.workers.empty()) {
            std::unique_lock lock(p.mutex);
            p.ready.wait(lock,[&p]{return !p.completed.empty();});
        }
    }
}
std::span<const TileRef> TileStream::update(const Camera& camera,std::uint32_t issue,
                                            std::uint32_t limit,const Upload& upload,const Camera* future) {
    return update_path(camera,issue,limit,upload,
                       future?std::span{future,1}:std::span<const Camera>{});
}
std::span<const TileRef> TileStream::update_path(const Camera& camera,std::uint32_t issue,
        std::uint32_t limit,const Upload& upload,std::span<const Camera> path) {
    return impl_->update(camera,issue,limit,upload,path);
}
std::span<const TileRef> TileStream::visible() const noexcept { return impl_->tiles.visible(); }
void TileStream::invalidate(Cell cell) {
    impl_->tiles.invalidate(cell);
    if (cache_stats().pages) impl_->cache.invalidate(TileChanges(std::span{&cell,1}));
}
void TileStream::invalidate(const TileChanges& changes) {
    impl_->tiles.invalidate(changes);
    impl_->cache.invalidate(changes);
}
DecodedCacheStats TileStream::cache_stats() const noexcept { return impl_->cache.stats(impl_->size); }
TileStats TileStream::stats() const noexcept { return impl_->tiles.stats(); }
std::size_t TileStream::backlog() const {
    auto& p = *impl_;
    std::lock_guard lock(p.mutex);
    return p.running+p.pending.size()+p.completed.size();
}
} // namespace meridian::planet
