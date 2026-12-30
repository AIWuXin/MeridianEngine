#pragma once
#include <meridian/archive.hpp>
#include <chrono>
#include <future>
#include <memory>
#include <utility>

namespace meridian {

template<class T>
struct Loaded {
    ArchiveId identity;
    T value;
};

// Single-owner handle. Parse into isolated state, then join and install at a
// caller-selected boundary. No value is returned until the last chunk, footer,
// checksum and physical end of stream have been verified. Destroying a busy
// loader waits for its worker. T can be move-only, e.g. a unique_ptr<World>.
template<class T>
class AsyncLoader {
public:
    using Parse=std::function<T(ArchiveReader&)>;
    AsyncLoader()=default;
    AsyncLoader(const AsyncLoader&)=delete;
    AsyncLoader& operator=(const AsyncLoader&)=delete;
    [[nodiscard]] bool submit(std::filesystem::path file,ReadLimits limits,Parse parse) {
        if (pending()) return false;
        if (!parse) throw std::invalid_argument("missing archive parser");
        result_=std::async(std::launch::async,
            [path=std::move(file),limits,fn=std::move(parse)]() mutable {
                Parse local;
                local.swap(fn); // release captures on the worker, even on open failure
                ArchiveInput input(path);
                ArchiveReader reader(input,limits);
                auto value=local(reader);
                reader.finish();
                // Keep the future movable even when T has no default
                // constructor or assignment on older standard libraries.
                return std::make_unique<Loaded<T>>(Loaded<T>{reader.identity(),std::move(value)});
            });
        return true;
    }
    [[nodiscard]] bool pending() const noexcept { return result_.valid(); }
    [[nodiscard]] bool ready() const {
        return pending() && result_.wait_for(std::chrono::seconds(0))==std::future_status::ready;
    }
    // Rethrows I/O and application exceptions. The handle is subsequently
    // reusable whether the load succeeded or failed.
    Loaded<T> join() {
        if (!pending()) throw std::logic_error("no pending load");
        auto complete=result_.get();
        return std::move(*complete);
    }
private:
    std::future<std::unique_ptr<Loaded<T>>> result_;
};
} // namespace meridian
