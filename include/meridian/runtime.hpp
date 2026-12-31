#pragma once

#include <meridian/command_log.hpp>
#include <meridian/executor.hpp>
#include <array>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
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

// A proof for every prefix of [now,end). "ordered" retains all original
// triggers. "idle" promises no writes, inputs, events or other effects.
// "batch" supplies an equivalent callback on a statically isolated system.
// "parallel" keeps the original trigger and callbacks on an isolated
// resource set. With spare lanes it can run alongside the ordered chain.
// Parallel systems then receive a one-lane executor. The ordered
// chain can use the remainder of its existing worker budget.
// A producer publishes an immutable history of its output for each
// tick. It has no incoming dependencies. Every reader must follow it by
// an explicit edge and declare "consumer": read just the current prefix,
// never the producer's final state. Otherwise the plan falls back to step.
enum class WindowMode { ordered, idle, batch, parallel, producer, consumer };
enum class WindowCut : std::uint32_t {
    request, bound, command, action, external, observation, save, migration,
    feedback, missing, dependency, stale, count
};
// Stable English identifiers for telemetry and diagnostics.
[[nodiscard]] constexpr std::string_view window_cut_name(WindowCut cut) noexcept {
    constexpr std::string_view names[]={"request","bound","command","action","external","observation",
        "save","migration","feedback","missing","dependency","stale"};
    static_assert(std::size(names)==static_cast<std::size_t>(WindowCut::count));
    return cut<WindowCut::count?names[static_cast<std::size_t>(cut)]:"unknown";
}
struct WindowHint {
    Tick end;
    WindowMode mode=WindowMode::ordered;
    WindowCut cut=WindowCut::action;
};
struct WindowResult {
    Tick steps{};
    WindowCut cut=WindowCut::request;
    // All committed events in tick, plan and local sequence order. events()
    // on Runtime itself still returns only the last completed tick's events.
    std::vector<Event> events;
    Tick first{};
    SystemId limited_by{}; // Tightest system proof, zero for a host/runtime limit.
    [[nodiscard]] Tick end() const noexcept {return first+steps;}
    // Borrow the ordered events for one committed tick. A silent tick gives
    // an empty span. Asking outside [first,end()) is an error.
    [[nodiscard]] std::span<const Event> events_at(Tick tick) const &;
    std::span<const Event> events_at(Tick) const &&=delete;
};
struct WindowStats {
    // Ranges are multi-tick commits. The other nonempty calls are singles.
    // idle_ticks and batch_ticks count system-ticks across all systems.
    std::uint64_t ranges{},range_ticks{},singles{},idle_ticks{},bulk_calls{},batch_ticks{},events{};
    std::uint64_t parallel_ranges{},parallel_ticks{},assisted_ranges{},loans{};
    std::array<std::uint64_t,static_cast<std::size_t>(WindowCut::count)> cuts{};
    [[nodiscard]] std::uint64_t cuts_for(WindowCut cut) const {
        return cuts.at(static_cast<std::size_t>(cut));
    }
};

enum class WorkerLending {
    disabled,          // Strict partition lane budgets.
    after_partition,   // After every primary callback has returned.
    after_chain        // Also while isolated parallel callbacks finish.
};
struct RuntimeConfig {
    std::uint64_t seed{},rules{};
    std::uint32_t lanes=1; // Total, including both dispatchers.
    std::uint32_t independent_lanes=UINT32_MAX; // Automatic split if useful.
    bool profile=false;
    Tick first=0;
    // Idle primary lanes may help Executor::run in a purely batched
    // independent partition. Opt in only for block-indexed state.
    // Its simultaneous tasks may exceed the resident lane count,
    // never the total runtime budget.
    WorkerLending lending=WorkerLending::disabled;
};
struct SystemStats {
    SystemId id{};
    Partition group{};
    std::uint64_t calls{},nanoseconds{},longest_ns{};
    std::uint64_t bulk_calls{},batch_ticks{};
};
struct RuntimeStats {
    Tick boundary{};
    std::uint64_t completed{},joins{},wait_ns{},fallback_steps{};
    std::uint32_t primary_lanes{},independent_lanes{};
    std::string fallback;
    std::vector<SystemStats> systems;
    WindowStats windows{};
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
    template<class> friend class WindowStream;
    [[nodiscard]] std::uint64_t dispatch_id() const;
    [[nodiscard]] bool consumes(SystemId producer) const;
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
    [[nodiscard]] Tick end() const; // exclusive, normally tick()+1
    [[nodiscard]] std::uint64_t sample_at(Tick at,std::uint64_t object,std::uint64_t occurrence=0) const;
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
    // Ordered timestamps within this callback. Sequence restarts each tick.
    void emit_at(Tick at,std::uint32_t payload) const;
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
    // Optional, before start. The pure probe sees a complete boundary.
    // Its second argument is an absolute proposed end. Other systems may
    // tighten it. A probe cannot grant permission beyond an external input
    // which could affect its system. The batch callback receives [tick,end).
    using Probe=std::function<WindowHint(const BoundaryView&,Tick)>;
    void declare_window(SystemId id,Probe probe,std::function<void(const StepView&)> batch={});
    // Optional application-level consistency check registered before start().
    // Throw to reject a decoded candidate without replacing the live world.
    void check_restore(std::function<void(const BoundaryView&)> validate);
    void start();
    // Optional, non-authoritative initialization for engine-owned threads.
    // Lane zero is always the caller. Every other lane is initialized once,
    // including the independent dispatcher. See Executor::WorkerSetup.
    void start(const Executor::WorkerSetup& setup);
    [[nodiscard]] Tick now() const noexcept;
    [[nodiscard]] RuntimeStats stats() const;
    [[nodiscard]] bool paused() const noexcept;
    void pause(bool value=true) noexcept;
    void request_stop() noexcept;
    [[nodiscard]] bool stop_requested() const noexcept;
    // Explicit single-step ignores pause. Stop takes effect between steps.
    [[nodiscard]] bool step();
    [[nodiscard]] Tick advance(Tick limit);
    // One bounded commit, possibly shorter than requested. Call again to
    // continue. No internal command is consumed ahead of its tick. Use
    // observe_each for observers requiring every intermediate boundary.
    // Stop and pause are checked between commits. A nonzero request that
    // cannot safely span several ticks uses the original single step.
    static constexpr Tick max_window=256;
    [[nodiscard]] WindowResult advance_window(Tick limit,bool observe_each=false);
    // Same contract, preserving the caller's event buffer capacity. A new
    // invocation invalidates all spans into output. Use only on the owner
    // thread and keep output private until the call returns.
    void advance_window_into(WindowResult& output,Tick limit,bool observe_each=false);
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
