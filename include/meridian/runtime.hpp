#pragma once

#include <meridian/command_log.hpp>
#include <meridian/executor.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <typeindex>
#include <utility>
#include <vector>

namespace meridian {
using SystemId=std::uint32_t;
using ResourceId=std::uint32_t;

struct Trigger {
    // Every period at the given offset, or once when any input has the
    // requested operation. The input batch always contains ALL due commands.
    Tick period=1,offset=0;
    std::uint32_t operation=0;
    static constexpr Trigger every(Tick interval,Tick at=0) { return {interval,at,0}; }
    static constexpr Trigger on(std::uint32_t op) { return {0,0,op}; }
};
enum class Partition { primary, independent };
struct SystemSpec {
    SystemId id{};
    std::vector<ResourceId> reads{},writes{};
    std::vector<SystemId> after{},before{};
    Trigger trigger{};
    Partition group=Partition::primary;
    std::uint32_t revision=1;
};

struct RuntimeConfig {
    std::uint64_t seed{},rules{};
    std::uint32_t lanes=1; // Total, including both dispatchers.
    std::uint32_t independent_lanes=UINT32_MAX; // Automatic split if useful.
    bool profile=false;
    Tick first=0;
};
struct SystemStats {
    SystemId id{};
    Partition group{};
    std::uint64_t calls{},nanoseconds{},longest_ns{};
};
struct RuntimeStats {
    Tick boundary{};
    std::uint64_t completed{},joins{},wait_ns{},fallback_steps{};
    std::uint32_t primary_lanes{},independent_lanes{};
    std::string fallback;
    std::vector<SystemStats> systems;
};

namespace detail { struct StepScope; struct RuntimeState; }

// Non-owning, synchronous inspection. The callback sees all resources,
// pending commands and the last event batch at one complete boundary.
// During a restore check these belong to the detached candidate only.
// No reference or span from this view may outlive the callback.
class BoundaryView {
    friend class Runtime;
    struct Data;
    const Data& data_;
    explicit BoundaryView(const Data& data):data_(data) {}
    [[nodiscard]] const void* resource(ResourceId id,std::type_index type) const;
public:
    BoundaryView(const BoundaryView&)=delete;
    BoundaryView& operator=(const BoundaryView&)=delete;
    [[nodiscard]] Tick tick() const noexcept;
    [[nodiscard]] std::uint64_t seed() const noexcept;
    [[nodiscard]] std::span<const Event> events() const noexcept;
    void pending(const std::function<void(const Command&)>& visit) const;
    template<class T> [[nodiscard]] const T& read(ResourceId id) const {
        return *static_cast<const T*>(resource(id,typeid(T)));
    }
};

// Callback-scoped capability. Copies expire on return, including on failure.
// Obtain references on the dispatcher, then pass disjoint ranges into run().
// References, spans and workers may never escape a callback or its barrier.
class StepView {
    friend struct detail::RuntimeState;
    detail::StepScope* scope_{};
    std::uint64_t epoch_{};
    std::weak_ptr<void> lifetime_;
    explicit StepView(detail::StepScope& scope);
    [[nodiscard]] detail::StepScope& checked() const;
    [[nodiscard]] void* data(ResourceId id,std::type_index type,bool writable) const;
public:
    StepView()=default;
    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] SystemId system() const;
    [[nodiscard]] Tick tick() const;
    [[nodiscard]] std::uint64_t seed() const;
    [[nodiscard]] std::uint64_t sample(std::uint64_t object,std::uint64_t occurrence=0) const;
    [[nodiscard]] Executor& workers() const;
    [[nodiscard]] std::span<const Command> commands() const;
    template<class T> [[nodiscard]] const T& read(ResourceId id) const {
        return *static_cast<const T*>(data(id,typeid(T),false));
    }
    template<class T> [[nodiscard]] T& write(ResourceId id) const {
        return *static_cast<T*>(data(id,typeid(T),true));
    }
    // Checks a declared dependency on a host-managed channel.
    void require(ResourceId id,bool writable=false) const;
    // Published only after the complete step, in plan and local sequence order.
    void emit(std::uint32_t payload) const;
};

class RuntimeImage {
    friend class Runtime;
    ArchiveId id_{};
    std::string bytes_;
    RuntimeImage(ArchiveId id,std::string bytes):id_(id),bytes_(std::move(bytes)) {}
public:
    [[nodiscard]] ArchiveId identity() const noexcept { return id_; }
    [[nodiscard]] const std::string& bytes() const & noexcept { return bytes_; }
    [[nodiscard]] std::string bytes() && noexcept { return std::move(bytes_); }
    const std::string& bytes() const &&=delete;
    // Immutable. Can be written on a background thread without the runtime.
    ArchiveId save(const std::filesystem::path& path,WriteOptions options={}) const;
};

// Single owner. Registration closes at start(). There is no speculative
// advancement. Calls racing a mutation or recursively entering it are rejected.
// now(), pause(), paused() and request_stop() may be used during advancement.
// A worker failure joins all active branches and quarantines the world until
// restore. The application must join the owner before destroying the runtime.
class Runtime {
    using Encode=std::function<void(const void*,ArchiveWriter&,std::uint32_t&)>;
    using Decode=std::function<std::shared_ptr<void>(ArchiveReader&,std::uint32_t&,std::uint32_t)>;
    std::unique_ptr<detail::RuntimeState> p_;
    void add(ResourceId,std::shared_ptr<void>,std::type_index,std::uint32_t,Encode,Decode);
public:
    explicit Runtime(RuntimeConfig config={});
    Runtime(const Runtime&)=delete;
    Runtime& operator=(const Runtime&)=delete;
    ~Runtime();
    // Encode/decode consume strictly increasing chunk tags, advancing tag by
    // reference. Decode constructs detached state and handles earlier revisions.
    // All durable mutable data must belong to registered resources.
    template<class T,class Writer,class Reader>
    void resource(ResourceId id,T initial,std::uint32_t revision,Writer encode,Reader decode) {
        add(id,std::make_shared<T>(std::move(initial)),typeid(T),revision,
            [fn=std::move(encode)](const void* data,ArchiveWriter& out,std::uint32_t& tag) {
                fn(*static_cast<const T*>(data),out,tag);
            },[fn=std::move(decode)](ArchiveReader& in,std::uint32_t& tag,std::uint32_t rev) {
                return std::make_shared<T>(fn(in,tag,rev));
            });
    }
    // Adapter for an existing archive owner. Channels use the same planner
    // and access rules. Do not mix with managed resources or runtime archives.
    void channel(ResourceId id);
    void system(SystemSpec spec,std::function<void(const StepView&)> run);
    // Optional application-level consistency check registered before start().
    // Throw to reject a decoded candidate without replacing the live world.
    void check_restore(std::function<void(const BoundaryView&)> validate);
    void start();
    [[nodiscard]] Tick now() const noexcept;
    [[nodiscard]] RuntimeStats stats() const;
    [[nodiscard]] bool paused() const noexcept;
    void pause(bool value=true) noexcept;
    void request_stop() noexcept;
    // Explicit single-step ignores pause. Stop takes effect between steps.
    [[nodiscard]] bool step();
    [[nodiscard]] Tick advance(Tick limit);
    // Copies arguments. Duplicate keys, late commands and invalid batches are
    // rejected atomically. Keys are (tick, phase, source, sequence).
    [[nodiscard]] bool submit(std::span<const Command> batch);
    [[nodiscard]] std::vector<Event> events() const;
    // Synchronous inspection at a complete boundary. Do not let references escape.
    void inspect(const std::function<void(const BoundaryView&)>& visitor) const;
    template<class T,class F> void inspect(ResourceId id,F&& visitor) const {
        inspect([&](const BoundaryView& view) {visitor(view.read<T>(id));});
    }
    [[nodiscard]] RuntimeImage freeze() const;
    void restore(std::istream& input,ReadLimits limits={});
    void restore(const RuntimeImage& image);
    // Host-only adapter. At a validated archive boundary with no outstanding
    // runtime inputs or outputs. Never borrow the executor during a step.
    void resume_external(Tick at);
    [[nodiscard]] Executor& primary();
};
} // namespace meridian
