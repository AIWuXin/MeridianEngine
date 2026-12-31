#include <meridian/runtime.hpp>
#include <meridian/codec.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <exception>
#include <map>
#include <semaphore>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <tuple>

namespace meridian {
namespace detail {
using Id=std::uint32_t;
using Count=std::uint64_t;
using Steady=std::chrono::steady_clock;
constexpr Id runtime_schema=0x4d520001u;
constexpr Id max_commands=1'000'000;
constexpr Id max_words=16'777'216;
constexpr Id max_systems=1024;
using Ptr=std::shared_ptr<void>;
using std::to_string;
static Count elapsed(Steady::time_point begin) {
    return static_cast<Count>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        Steady::now()-begin).count());
}
struct Earlier {
    bool operator()(const Event& a,const Event& b) const noexcept {
        return std::tie(a.tick,a.phase,a.source,a.sequence)<std::tie(b.tick,b.phase,b.source,b.sequence);
    }
};
struct Agenda {
    std::map<Event,std::vector<Id>,Earlier> queue;
    std::size_t words{};

    bool insert(Tick at,std::span<const Command> batch) {
        if (batch.size()>max_commands-queue.size()) return false;
        Agenda next;
        for (const auto& [e,values]:batch) {
            if (e.tick<at || e.tick==UINT64_MAX || values.size()>CommandLog::max_arguments ||
                values.size()>max_words-words-next.words || queue.contains(e) ||
                !next.queue.try_emplace(e,values.begin(),values.end()).second) return false;
            next.words+=values.size();
        }
        queue.merge(next.queue);
        words+=next.words;
        return true;
    }
    void write(ArchiveWriter& w) const {
        w.begin({2,1,4+28ULL*queue.size()+4ULL*words});
        w.integer(static_cast<Id>(queue.size()));
        for (const auto& [e,args]:queue) {
            w.integer(e.tick);
            w.integer(e.phase);
            w.integer(e.source);
            w.integer(e.sequence);
            w.integer(e.payload);
            w.integer(static_cast<Id>(args.size()));
            w.array<Id>(args);
        }
        w.end();
    }
    static Agenda read(ArchiveReader& r) {
        static_cast<void>(r.expect(2));
        const Id n=r.integer<Id>();
        if (n>max_commands || r.remaining()<28ULL*n) throw ArchiveError("invalid command count");
        Agenda a;
        for (Id i=0;i<n;++i) {
            Event e{r.integer<Tick>(),r.integer<Id>(),r.integer<Id>(),r.integer<Id>(),r.integer<Id>()};
            const Id size=r.integer<Id>();
            if (e.tick<r.info().tick || e.tick==UINT64_MAX || size>CommandLog::max_arguments ||
                size>max_words-a.words || 4ULL*size>r.remaining() ||
                (i && !Earlier{}(a.queue.rbegin()->first,e))) throw ArchiveError("invalid pending command");
            auto& args=a.queue[e];
            args.resize(size);
            r.array<Id>(args);
            a.words+=size;
        }
        r.end();
        return a;
    }
};
struct Resource {
    Ptr value;
    std::type_index type;
    Id revision;
    std::function<void(const void*,ArchiveWriter&,Id&)> encode;
    std::function<Ptr(ArchiveReader&,Id&,Id)> decode;
};
struct StepScope {
    RuntimeState* world;
    SystemSpec spec;
    std::function<void(const StepView&)> run;
    Id phase{};
    Count epoch{};
    Executor* executor{};
    std::unique_ptr<Executor> serial;
    std::vector<Event> out;
    SystemStats stats{};
    Runtime::Probe probe;
    std::function<void(const StepView&)> batch;
    Tick at{},until{};
    WindowMode mode=WindowMode::ordered;
    bool isolated=true,has_input=false,forward=true;
    std::vector<const StepScope*> readers,predecessors;
    bool bulk() const noexcept {return mode==WindowMode::batch || mode==WindowMode::producer;}
    explicit StepScope(RuntimeState* owner,SystemSpec descriptor,std::function<void(const StepView&)> function)
        :world(owner),spec(std::move(descriptor)),run(std::move(function)) {}
    bool permits(Id key,bool write) const {
        return std::binary_search(spec.writes.begin(),spec.writes.end(),key) ||
            (!write && std::binary_search(spec.reads.begin(),spec.reads.end(),key));
    }
};
static thread_local const StepScope* active=nullptr;

struct RuntimeState {
    struct Guard {
        std::atomic_flag& busy;
        explicit Guard(RuntimeState& s):busy(s.busy) {
            if (busy.test_and_set(std::memory_order_acquire)) throw std::logic_error("runtime busy");
        }
        ~Guard() {busy.clear(std::memory_order_release);}
    };
    std::atomic_flag busy=ATOMIC_FLAG_INIT;
    RuntimeConfig config;
    std::atomic<Tick> boundary;
    std::atomic<bool> paused{false},stop{false};
    bool complete=true,external=false;
    Ptr life=std::make_shared<char>();
    std::map<Id,Resource> resources;
    std::map<Id,StepScope> systems;
    std::vector<Id> description;
    std::vector<StepScope*> plan,first,second;
    std::unique_ptr<Executor> main,other;
    Agenda agenda;
    std::vector<Command> inputs;
    std::vector<Event> published;
    std::function<void(const BoundaryView&)> restore_check;
    Tick tick,until{};
    // Never restored or reused. A producer stream from an earlier
    // attempt must not be mistaken for a new run of the same ticks.
    Count dispatch_id{};
    RuntimeStats counters;
    std::binary_semaphore ready{0},done{0};
    bool closing=false;
    struct Failure {Id phase=UINT32_MAX; std::exception_ptr error; Tick at=UINT64_MAX;};
    Failure remote;
    std::thread dispatcher;

    explicit RuntimeState(RuntimeConfig c):config(c),boundary(c.first),tick(c.first) {
        if (c.lending<WorkerLending::disabled || c.lending>WorkerLending::after_chain)
            throw std::invalid_argument("unknown worker lending policy");
        if (!c.lanes || c.lanes>256 || (c.independent_lanes!=UINT32_MAX && c.independent_lanes>=c.lanes))
            throw std::invalid_argument("invalid runtime lane budget");
    }
    ~RuntimeState() {
        if (dispatcher.joinable()) {
            closing=true;
            ready.release();
            dispatcher.join();
        }
    }
    void open() const {
        if (main) throw std::logic_error("runtime registration closed");
    }
    void check(bool need_complete=true) const {
        if (!main) throw std::logic_error("runtime not started");
        if (need_complete && !complete) throw std::logic_error("incomplete runtime step, restore required");
    }
    void managed() const {
        if (external) throw std::logic_error("use host channel archive");
    }
    void compile();
    void create_workers(const Executor::WorkerSetup& setup);
    Failure run(const std::vector<StepScope*>& group) noexcept;
    Failure dispatch(std::span<StepScope* const> tasks) noexcept;
    Failure invoke(StepScope& task,Tick at,Tick end,bool batch) noexcept;
    void help_independent();
    void run_groups(bool launch);
    void step(WindowResult* result=nullptr);
    void range(Tick end,WindowResult& result);
};

static void normalize(std::vector<Id>& ids) {
    std::sort(ids.begin(),ids.end());
    ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
}
void RuntimeState::compile() {
    if (systems.empty()) throw std::invalid_argument("no systems registered");
    plan.clear();
    first.clear();
    second.clear();
    description.clear();
    counters={};
    std::map<Id,std::set<Id>> edges;
    std::map<Id,Id> degree;
    for (auto& entry:systems) {
        const Id id=entry.first;
        auto& task=entry.second;
        degree[id]=0;
        auto& s=task.spec;
        auto check_resource=[&](Id resource) {
            if (!resources.contains(resource)) throw std::invalid_argument("system "+to_string(id)+
                " missing resource "+to_string(resource));
        };
        normalize(s.reads);
        normalize(s.writes);
        for (Id key:s.reads) check_resource(key);
        for (Id key:s.writes) check_resource(key);
        auto dependency=[&](Id other_id) {
            if (!systems.contains(other_id)) throw std::invalid_argument("system "+to_string(id)+
                " missing dependency "+to_string(other_id));
        };
        for (Id pred:s.after) {dependency(pred);edges[pred].insert(id);}
        for (Id succ:s.before) {dependency(succ);edges[id].insert(succ);}
    }
    for (const auto& pair:edges) for (Id to:pair.second) ++degree[to];
    std::set<Id> available;
    for (const auto& [id,count]:degree) if (!count) available.insert(id);
    while (!available.empty()) {
        const Id id=*available.begin();
        available.erase(available.begin());
        auto& task=systems.at(id);
        task.phase=static_cast<Id>(plan.size());
        plan.push_back(&task);
        for (Id to:edges[id]) if (!--degree[to]) available.insert(to);
    }
    if (systems.size()!=plan.size()) {
        // Follow unconsumed predecessors until an actual cycle closes.
        Id at=0;
        for (const auto& pair:degree) if (pair.second) {at=pair.first;break;}
        std::vector<Id> path;
        for (;;) {
            auto seen=std::find(path.begin(),path.end(),at);
            if (seen!=path.end()) {
                auto msg="dependency cycle "+to_string(at);
                for (auto it=path.end();it!=seen;) msg+=" -> "+to_string(*--it);
                throw std::invalid_argument(msg);
            }
            path.push_back(at);
            for (const auto& pair:edges)
                if (degree[pair.first] && pair.second.contains(at)) {at=pair.first;break;}
        }
    }
    // Static Kahn order resolves same-group conflicts. A cross-group edge
    // (including a read-after-write hazard) collapses to the very same order.
    auto& reason=counters.fallback;
    bool requested=false;
    for (const auto* task:plan) {
        const auto& s=task->spec;
        requested|=s.group==Partition::independent;
        // Persist semantic properties only. Partition hints are replaceable.
        description.insert(description.end(),{s.id,s.revision,static_cast<Id>(s.trigger.period),
            static_cast<Id>(s.trigger.period>>32),static_cast<Id>(s.trigger.offset),
            static_cast<Id>(s.trigger.offset>>32),s.trigger.operation});
        auto list=[&](const auto& values) {
            description.push_back(static_cast<Id>(values.size()));
            description.insert(description.end(),values.begin(),values.end());
        };
        list(s.reads);
        list(s.writes);
        list(edges[s.id]);
        for (Id to:edges[s.id]) if (reason.empty() && s.group!=systems.at(to).spec.group)
            reason="dependency "+to_string(s.id)+" -> "+to_string(to);
        for (const auto* b:plan) {
            if (!reason.empty() || s.group==b->spec.group) continue;
            for (Id r:s.writes) if (b->permits(r,false)) {
                reason="resource "+to_string(r)+" systems "+to_string(s.id)+" and "+to_string(b->spec.id);
                break;
            }
        }
    }
    // Interval execution can reorder work only across disjoint systems.
    // A silent source can still feed readers of its unchanged state.
    for (auto* a:plan) {
        a->isolated=true;
        a->has_input=false;
        a->forward=true;
        a->readers.clear();
        a->predecessors.clear();
        const auto aid=a->spec.id;
        for (const auto* b:plan) if (a!=b) {
            const auto bid=b->spec.id;
            if (edges[bid].contains(aid)) {
                a->has_input=true;
                a->predecessors.push_back(b);
            }
            const bool before=edges[aid].contains(bid);
            if (before) {
                a->isolated=false;
                a->readers.push_back(b);
            }
            for (Id key:b->spec.writes) if (a->permits(key,false)) a->has_input=true;
            for (Id key:a->spec.writes) if (b->permits(key,false)) {
                a->isolated=false;
                // A writer's outputs may be consumed only through an
                // explicit, forward read-only edge. Shared writes and
                // incoming reads also set has_input above.
                if (!before || b->permits(key,true)) a->forward=false;
            }
        }
        a->isolated&=!a->has_input;
    }
    if (requested && reason.empty() && (config.lanes==1 || !config.independent_lanes))
        reason="single group budget";
    for (auto* task:plan) {
        const bool separate=reason.empty() && task->spec.group==Partition::independent;
        (separate?second:first).push_back(task);
    }
    if (first.empty()) {
        reason="no primary task";
        first.swap(second);
    }
}

void RuntimeState::create_workers(const Executor::WorkerSetup& setup) {
    const Id lanes=second.empty()?0:(config.independent_lanes==UINT32_MAX?
        config.lanes/2:config.independent_lanes);
    const auto base=config.lanes-lanes;
    auto a=std::make_unique<Executor>(base,setup);
    std::unique_ptr<Executor> b;
    if (lanes) {
        if (setup) b=std::make_unique<Executor>(lanes,[&](Id i){setup(base+i);});
        else b=std::make_unique<Executor>(lanes);
    }
    counters.primary_lanes=a->lanes();
    counters.independent_lanes=lanes;
    for (auto* task:plan) {
        bool side=lanes && task->spec.group==Partition::independent;
        task->executor=side?b.get():a.get();
        task->stats={task->spec.id,side?Partition::independent:Partition::primary};
    }
    if (lanes) dispatcher=std::thread([this,base,&setup,initialize=bool(setup)] {
        if (initialize) {
            try {setup(base);}
            catch (...) {remote.error=std::current_exception();done.release();return;}
            done.release();
        }
        for (;;) {
            ready.acquire();
            if (closing) return;
            remote=run(second);
            done.release();
        }
    });
    if (lanes && setup) {
        done.acquire();
        if (remote.error) {
            dispatcher.join();
            std::rethrow_exception(std::exchange(remote.error,{}));
        }
    }
    main=std::move(a);
    other=std::move(b);
}

RuntimeState::Failure RuntimeState::invoke(StepScope& task,Tick at,Tick end,bool batch) noexcept {
    auto* previous=active;
    active=&task;
    task.at=at;
    task.until=end;
    try {
        if (task.epoch==UINT64_MAX) throw std::overflow_error("system view exhausted");
        ++task.epoch;
        const auto begin=config.profile?Steady::now():Steady::time_point{};
        (batch?task.batch:task.run)(StepView{task});
        if (config.profile) {
            const Count ns=elapsed(begin);
            task.stats.nanoseconds+=ns;
            task.stats.longest_ns=std::max(task.stats.longest_ns,ns);
        }
        ++task.stats.calls;
    } catch (...) {
        active=previous;
        return {task.phase,std::current_exception(),at};
    }
    active=previous;
    return {};
}
RuntimeState::Failure RuntimeState::run(const std::vector<StepScope*>& group) noexcept {
    for (auto* task:group) task->out.clear();
    if (until-tick==1 || group.size()<2 || group.front()->executor->lanes()==1 ||
        std::none_of(group.begin(),group.end(),[](auto* s){return s->mode==WindowMode::parallel;}))
        return dispatch(group);
    // A partition owns its executor until the join. A parallel strand
    // cannot share a writable resource or an ordering edge with any task.
    // The residual chain still runs tick by tick with the available lanes.
    try {
        auto& pool=*group.front()->executor;
        std::vector<StepScope*> chain,independent;
        for (auto* s:group) {
            (s->mode==WindowMode::parallel?independent:chain).push_back(s);
            if (s->mode==WindowMode::parallel && !s->serial) s->serial=std::make_unique<Executor>(1);
        }
        const auto count=static_cast<Id>(independent.size()+(!chain.empty()?1:0));
        std::vector<Failure> failures(count);
        for (auto* s:independent) s->executor=s->serial.get();
        struct Restore {
            const std::vector<StepScope*>& group;
            Executor& pool;
            ~Restore() {for (auto* s:group) s->executor=&pool;}
        } restore{independent,pool};
        auto run_one=[&](Id i,Range) {failures[i]=dispatch({independent.data()+i,1});};
        if (chain.empty()) pool.run(count,1,run_one);
        else pool.alongside(count-1,run_one,[&]{
            failures.back()=dispatch(chain);
            // This is the final use of the shared primary pool. Parallel
            // strands still running own private serial executors, so the
            // unoccupied lanes can help a disjoint batch immediately.
            if (config.lending==WorkerLending::after_chain && &group==&first && other && !failures.back().error)
                help_independent();
        });
        return *std::min_element(failures.begin(),failures.end(),[](const auto& a,const auto& b) {
            return std::tie(a.at,a.phase)<std::tie(b.at,b.phase);
        });
    } catch (...) {return {0,std::current_exception(),tick};}
}
RuntimeState::Failure RuntimeState::dispatch(std::span<StepScope* const> group) noexcept {
    // Skip iteration completely on a silent or entirely batched partition.
    // Producers fill their immutable streams in the first iteration,
    // strictly before their consumers. Batches are entirely isolated.
    const bool range=until-tick>1;
    bool ordered=!range;
    if (range) for (auto* task:group) ordered|=!task->bulk() && task->mode!=WindowMode::idle;
    for (Tick at=tick;at<until;++at) {
        for (auto* task:group) {
            if (range && (task->bulk() || task->mode==WindowMode::idle)) {
                if (at==tick && task->bulk()) {
                    auto result=invoke(*task,at,until,true);
                    if (result.error) return result;
                }
                continue;
            }
            const auto& rule=task->spec.trigger;
            if (rule.period) {
                if (at%rule.period!=rule.offset) continue;
            } else if (std::none_of(inputs.begin(),inputs.end(),[&](const Command& c) {
                return c.event.payload==rule.operation;
            })) continue;
            auto result=invoke(*task,at,at+1,false);
            if (result.error) return result;
        }
        if (!ordered) break;
    }
    return {};
}
void RuntimeState::help_independent() {
    if (!std::all_of(second.begin(),second.end(),[](auto* s){return s->mode==WindowMode::batch;}) ||
        !other->available()) return;
    std::atomic<Id> loans=0;
    main->run(main->lanes(),1,[&](Id,Range) {
        if (other->assist()) loans.fetch_add(1,std::memory_order_relaxed);
    });
    if (const auto used=loans.load(std::memory_order_relaxed)) {
        ++counters.windows.assisted_ranges;
        counters.windows.loans+=used;
    }
}
void RuntimeState::run_groups(bool launch) {
    if (dispatch_id==UINT64_MAX) throw std::overflow_error("runtime dispatch id exhausted");
    ++dispatch_id;
    const auto before=counters.windows.assisted_ranges;
    if (launch) ready.release();
    auto failure=run(first);
    if (launch) {
        const auto wait=config.profile?Steady::now():Steady::time_point{};
        if (config.lending!=WorkerLending::disabled && until-tick>1 && !failure.error && before==counters.windows.assisted_ranges) {
            try {help_independent();}
            catch (...) {failure={0,std::current_exception(),tick};}
        }
        done.acquire();
        if (config.profile) counters.wait_ns+=elapsed(wait);
        ++counters.joins;
        if (std::tie(remote.at,remote.phase)<std::tie(failure.at,failure.phase)) failure=remote;
    }
    if (failure.error) std::rethrow_exception(failure.error);
}

void RuntimeState::step(WindowResult* result) {
    if (tick==UINT64_MAX) throw std::overflow_error("runtime tick exhausted");
    inputs.clear();
    auto end=agenda.queue.begin();
    std::size_t words=0;
    while (end!=agenda.queue.end() && end->first.tick==tick) {
        inputs.push_back({end->first,end->second});
        words+=end->second.size();
        ++end;
    }
    complete=false;
    until=tick+1;
    run_groups(other!=nullptr);
    published.clear();
    for (auto* task:plan) if (!task->out.empty()) {
        if (task->out.size()>max_commands-published.size()) throw std::length_error("event limit");
        published.insert(published.end(),task->out.begin(),task->out.end());
    }
    if (result) result->events=published;
    inputs.clear();
    agenda.queue.erase(agenda.queue.begin(),end);
    agenda.words-=words;
    if (!counters.fallback.empty()) ++counters.fallback_steps;
    ++counters.completed;
    complete=true;
    boundary.store(++tick,std::memory_order_release);
}
// No commands inside a multi-tick window. Only the owner publishes, and
// only after both partitions have completed. No task consults a peer's
// cursor. Each event stream is already in timestamp and sequence order.
void RuntimeState::range(Tick end,WindowResult& result) {
    complete=false;
    until=end;
    inputs.clear();
    const bool launch=std::any_of(second.begin(),second.end(),[](const auto* s) {
        return s->mode!=WindowMode::idle;
    });
    if (!launch) for (auto* task:second) task->out.clear();
    run_groups(launch);
    published.clear();
    std::size_t count=0;
    for (const auto* task:plan) count+=task->out.size();
    if (count) {
        result.events.reserve(count);
        std::array<std::size_t,max_systems> read{};
        for (Tick at=tick;at<end;++at) {
            const auto begin=result.events.size();
            for (std::size_t i=0;i<plan.size();++i) {
                const auto& out=plan[i]->out;
                auto& pos=read[i];
                while (pos<out.size() && out[pos].tick==at) {
                    if (result.events.size()-begin>=max_commands) throw std::length_error("event limit");
                    result.events.push_back(out[pos++]);
                }
            }
            if (at==end-1) {
                auto last=std::span{result.events}.subspan(begin);
                published.assign(last.begin(),last.end());
            }
        }
        if (result.events.size()!=count) throw std::logic_error("out-of-window event");
    }
    auto& stats=counters.windows;
    bool parallel=false;
    for (auto* task:plan) {
        if (task->mode==WindowMode::parallel && task->executor->lanes()>1 &&
            (task->executor==main.get()?first:second).size()>1) parallel=true;
        if (task->mode==WindowMode::idle) stats.idle_ticks+=end-tick;
        if (task->bulk()) {
            ++task->stats.bulk_calls;
            task->stats.batch_ticks+=end-tick;
            ++stats.bulk_calls;
            stats.batch_ticks+=end-tick;
        }
    }
    if (parallel) {
        ++stats.parallel_ranges;
        stats.parallel_ticks+=end-tick;
    }
    counters.completed+=end-tick;
    tick=end;
    complete=true;
    boundary.store(tick,std::memory_order_release);
}
} // namespace detail

using detail::RuntimeState;
using detail::StepScope;
using detail::Id;
struct BoundaryView::Data {
    const RuntimeState& owner;
    Tick tick;
    std::uint64_t seed;
    const detail::Agenda& pending;
    std::span<const Event> events;
    const std::map<Id,detail::Ptr>* staging=nullptr;
};
Tick BoundaryView::tick() const noexcept {return data_.tick;}
std::uint64_t BoundaryView::seed() const noexcept {return data_.seed;}
std::span<const Event> BoundaryView::events() const noexcept {return data_.events;}
const void* BoundaryView::resource(Id id,std::type_index type) const {
    const auto& entry=data_.owner.resources.at(id);
    if (!entry.value || type!=entry.type) throw std::logic_error("resource type mismatch "+std::to_string(id));
    return data_.staging?data_.staging->at(id).get():entry.value.get();
}
void BoundaryView::pending(const std::function<void(const Command&)>& visit) const {
    for (const auto& [key,words]:data_.pending.queue) visit(Command{key,words});
}
StepView::StepView(StepScope& scope)
    :scope_(&scope),epoch_(scope.epoch),lifetime_(scope.world->life) {}
bool StepView::valid() const noexcept {
    return scope_ && scope_==detail::active && !lifetime_.expired() && scope_->epoch==epoch_;
}
StepScope& StepView::checked() const {
    if (!valid()) throw std::logic_error("expired or foreign system view");
    return *scope_;
}
std::uint64_t StepView::dispatch_id() const {return checked().world->dispatch_id;}
bool StepView::consumes(SystemId producer) const {
    const auto& s=checked();
    // A single step does not require window declarations, but an
    // undeclared reader has no ordering guarantee even for one tick.
    const bool single=s.world->until-s.world->tick==1;
    return (single || s.mode==WindowMode::consumer) &&
        std::any_of(s.predecessors.begin(),s.predecessors.end(),[&](const auto* p) {
            return p->spec.id==producer && (single || p->mode==WindowMode::producer);
        });
}
Tick StepView::tick() const {return checked().at;}
Tick StepView::end() const {return checked().until;}
std::uint64_t StepView::sample_at(Tick at,std::uint64_t object,std::uint64_t occurrence) const {
    const auto& task=checked();
    if (at<task.at || at>=task.until) throw std::out_of_range("sample outside system interval");
    return draw(task.world->config.seed,object,(std::uint64_t{task.spec.id}<<32)^mix64(at),occurrence);
}
SystemId StepView::system() const {return checked().spec.id;}
std::uint64_t StepView::seed() const {return checked().world->config.seed;}
std::uint64_t StepView::sample(std::uint64_t object,std::uint64_t occurrence) const {
    return sample_at(tick(),object,occurrence);
}
Executor& StepView::workers() const {return *checked().executor;}
std::span<const Command> StepView::commands() const {return checked().world->inputs;}
void StepView::require(Id id,bool writable) const {
    const auto& s=checked();
    if (!s.permits(id,writable)) throw std::logic_error("system "+std::to_string(s.spec.id)+
        (writable?" cannot write resource ":" cannot read resource ")+std::to_string(id));
}
void* StepView::data(Id id,std::type_index type,bool writable) const {
    require(id,writable);
    // A producer has already written the *final* value of the range.
    // Even a declared reader must use a slice, never that future state.
    if (!writable && scope_->mode==WindowMode::consumer && scope_->world->until-scope_->world->tick>1)
        for (const auto* p:scope_->predecessors)
            if (p->mode==WindowMode::producer && p->permits(id,true))
                throw std::logic_error("read producer output through a window stream");
    const auto& resources=scope_->world->resources;
    const auto& r=resources.at(id);
    if (r.type!=type || !r.value) throw std::logic_error("resource type mismatch "+std::to_string(id));
    return r.value.get();
}
void StepView::emit(Id payload) const {
    emit_at(tick(),payload);
}
void StepView::emit_at(Tick at,Id payload) const {
    auto& s=checked();
    if (at<s.at || at>=s.until || (!s.out.empty() && at<s.out.back().tick))
        throw std::out_of_range("invalid event time");
    const Id sequence=!s.out.empty() && s.out.back().tick==at?s.out.back().sequence+1:0;
    if (sequence>=detail::max_commands) throw std::length_error("system event limit");
    s.out.push_back({at,s.phase,s.spec.id,sequence,payload});
}

Runtime::Runtime(RuntimeConfig config):p_(std::make_unique<RuntimeState>(config)) {}
Runtime::~Runtime()=default;

void Runtime::add(Id id,std::shared_ptr<void> value,std::type_index type,Id rev,Encode encode,Decode decode) {
    RuntimeState::Guard guard(*p_);
    p_->open();
    const bool channel_only=!value;
    if (!id || (!channel_only && !rev) || (channel_only && p_->restore_check) ||
        (!p_->resources.empty() && p_->external!=channel_only))
        throw std::invalid_argument("invalid or mixed resource "+std::to_string(id));
    if (!p_->resources.emplace(id,detail::Resource{std::move(value),type,rev,std::move(encode),
        std::move(decode)}).second) throw std::invalid_argument("duplicate resource "+std::to_string(id));
    p_->external=channel_only;
}
void Runtime::channel(Id id) {add(id,{},typeid(void),0,{},{});}
void Runtime::check_restore(std::function<void(const BoundaryView&)> validate) {
    RuntimeState::Guard guard(*p_);
    p_->open();
    p_->managed();
    if (!validate || p_->restore_check) throw std::invalid_argument("invalid or duplicate restore check");
    p_->restore_check=std::move(validate);
}
void Runtime::system(SystemSpec spec,std::function<void(const StepView&)> run) {
    RuntimeState::Guard guard(*p_);
    p_->open();
    const Id id=spec.id;
    auto t=spec.trigger;
    if (!id || !spec.revision || !run || p_->systems.size()>=detail::max_systems ||
        (t.period?(t.offset>=t.period || t.operation!=0):t.offset!=0) ||
        (spec.group!=Partition::primary && spec.group!=Partition::independent))
        throw std::invalid_argument("invalid system "+std::to_string(id));
    if (!p_->systems.try_emplace(id,p_.get(),std::move(spec),std::move(run)).second)
        throw std::invalid_argument("duplicate system "+std::to_string(id));
}
void Runtime::declare_window(Id id,Probe probe,std::function<void(const StepView&)> batch) {
    RuntimeState::Guard guard(*p_);
    p_->open();
    const auto it=p_->systems.find(id);
    if (!probe || it==p_->systems.end() || it->second.probe)
        throw std::invalid_argument("invalid window declaration for system "+std::to_string(id));
    it->second.probe=std::move(probe);
    it->second.batch=std::move(batch);
}
void Runtime::start() {start({});}
void Runtime::start(const Executor::WorkerSetup& setup) {
    RuntimeState::Guard guard(*p_);
    p_->open();
    p_->compile();
    p_->create_workers(setup);
}
Tick Runtime::now() const noexcept {return p_->boundary.load(std::memory_order_acquire);}
RuntimeStats Runtime::stats() const {
    RuntimeState::Guard guard(*p_);
    p_->check(false);
    RuntimeStats result=p_->counters;
    result.boundary=p_->tick;
    for (const auto* task:p_->plan) result.systems.push_back(task->stats);
    return result;
}
bool Runtime::paused() const noexcept {return p_->paused.load();}
void Runtime::pause(bool value) noexcept {p_->paused.store(value);}
void Runtime::request_stop() noexcept {p_->stop.store(true);}
bool Runtime::stop_requested() const noexcept {return p_->stop.load();}
bool Runtime::step() {
    RuntimeState::Guard guard(*p_);
    p_->check();
    if (p_->stop.load()) return false;
    p_->step();
    return true;
}
Tick Runtime::advance(Tick limit) {
    RuntimeState::Guard guard(*p_);
    p_->check();
    Tick moved=0;
    while (moved<limit && !paused() && !p_->stop.load()) {
        p_->step();
        ++moved;
    }
    return moved;
}
std::span<const Event> WindowResult::events_at(Tick tick) const & {
    if (tick<first || tick>=end()) throw std::out_of_range("outside committed window");
    const auto begin=std::lower_bound(events.begin(),events.end(),tick,
        [](const Event& e,Tick t) {return e.tick<t;});
    const auto finish=std::upper_bound(begin,events.end(),tick,
        [](Tick t,const Event& e) {return t<e.tick;});
    return std::span<const Event>{begin,finish};
}
WindowResult Runtime::advance_window(Tick limit,bool observe_each) {
    WindowResult result;
    advance_window_into(result,limit,observe_each);
    return result;
}
void Runtime::advance_window_into(WindowResult& result,Tick limit,bool observe_each) {
    RuntimeState::Guard guard(*p_);
    p_->check();
    const auto now=p_->tick;
    result.first=now;
    result.steps=0;
    result.cut=WindowCut::request;
    result.limited_by=0;
    result.events.clear();
    if (!limit || paused() || stop_requested()) return;
    if (now==UINT64_MAX) throw std::overflow_error("runtime tick exhausted");
    const auto length=std::min({limit,max_window,UINT64_MAX-now});
    auto end=now+length;
    if (length<limit) result.cut=WindowCut::bound;
    SystemId probing=0;
    const auto single=[&](WindowCut why) {
        result.limited_by=probing;
        end=now+1;
        result.cut=why;
    };
    if (observe_each) single(WindowCut::observation);
    else if (!p_->counters.fallback.empty()) single(WindowCut::dependency);
    else if (!p_->agenda.queue.empty()) {
        const auto at=p_->agenda.queue.begin()->first.tick;
        if (at<=now) single(WindowCut::command);
        else if (at<end) {
            end=at;
            result.cut=WindowCut::command;
        }
    }
    const BoundaryView::Data data{*p_,now,p_->config.seed,p_->agenda,p_->published};
    const BoundaryView boundary{data};
    for (auto* task:p_->plan) {
        if (end==now+1) break;
        probing=task->spec.id;
        if (!task->probe) {single(WindowCut::missing);break;}
        const auto proof=task->probe(boundary,end);
        if (proof.cut>=WindowCut::count || proof.end<now) {single(WindowCut::stale);break;}
        if (proof.end==now) {single(proof.cut);break;}
        if (proof.mode==WindowMode::batch) {
            if (!task->batch) {single(WindowCut::missing);break;}
            if (!task->isolated || task->spec.trigger.period!=1) {single(WindowCut::dependency);break;}
        } else if (proof.mode==WindowMode::producer) {
            if (!task->batch) {single(WindowCut::missing);break;}
            if (task->has_input || !task->forward || task->spec.trigger.period!=1 || task->readers.empty()) {
                single(WindowCut::dependency);break;
            }
        } else if (proof.mode==WindowMode::parallel) {
            if (!task->isolated) {single(WindowCut::dependency);break;}
        } else if (proof.mode==WindowMode::idle) {
            if (task->has_input) {single(WindowCut::dependency);break;}
        } else if (proof.mode!=WindowMode::ordered && proof.mode!=WindowMode::consumer) {
            single(WindowCut::missing);break;
        }
        task->mode=proof.mode;
        if (proof.end<end) {
            end=proof.end;
            result.cut=proof.cut;
            result.limited_by=probing;
        }
    }
    // Check the handshake only when every callback supplied a proof.
    // Do not accidentally reuse a peer's mode from a previous request.
    if (end>now+1) for (const auto* task:p_->plan) if (task->mode==WindowMode::producer) {
        probing=task->spec.id;
        if (!std::all_of(task->readers.begin(),task->readers.end(),[](const auto* reader) {
            return reader->mode==WindowMode::consumer;
        })) {single(WindowCut::dependency);break;}
    }
    if (paused() || stop_requested()) return;
    auto& stats=p_->counters.windows;
    try {
        if (end==now+1) {
            p_->step(&result);
            ++stats.singles;
        } else {
            p_->range(end,result);
            ++stats.ranges;
            stats.range_ticks+=end-now;
        }
    } catch (...) {
        // A throwing callback or a failed merge cannot publish a prefix.
        result.events.clear();
        throw;
    }
    result.steps=end-now;
    ++stats.cuts[static_cast<std::size_t>(result.cut)];
    stats.events+=result.events.size();
}
bool Runtime::submit(std::span<const Command> batch) {
    RuntimeState::Guard guard(*p_);
    p_->check();
    p_->managed();
    return p_->agenda.insert(p_->tick,batch);
}
std::vector<Event> Runtime::events() const {
    RuntimeState::Guard guard(*p_);
    p_->check();
    return p_->published;
}
void Runtime::inspect(const std::function<void(const BoundaryView&)>& visitor) const {
    RuntimeState::Guard guard(*p_);
    p_->check();
    const BoundaryView::Data data{*p_,p_->tick,p_->config.seed,p_->agenda,p_->published};
    visitor(BoundaryView{data});
}
Executor& Runtime::primary() {
    RuntimeState::Guard guard(*p_);
    p_->check();
    return *p_->main;
}
void Runtime::resume_external(Tick at) {
    RuntimeState::Guard guard(*p_);
    p_->check(false);
    if (!p_->external || !p_->published.empty() || !p_->agenda.queue.empty())
        throw std::logic_error("not a host-only plan");
    p_->tick=at;
    p_->complete=true;
    p_->stop.store(false);
    p_->boundary.store(at,std::memory_order_release);
}

RuntimeImage Runtime::freeze() const {
    RuntimeState::Guard guard(*p_);
    p_->check();
    p_->managed();
    std::ostringstream stream(std::ios::binary);
    ArchiveWriter w(stream,{detail::runtime_schema,p_->config.rules,p_->tick});
    w.begin({1,1,16ULL+4ULL*p_->description.size()+8ULL*p_->resources.size()});
    w.integer(p_->config.seed);
    w.integer(static_cast<Id>(p_->description.size()));
    w.array<Id>(p_->description);
    w.integer(static_cast<Id>(p_->resources.size()));
    for (const auto& [id,r]:p_->resources) {
        w.integer(id);
        w.integer(r.revision);
    }
    w.end();
    p_->agenda.write(w);
    write_events(w,3,p_->published);
    Id tag=4;
    for (const auto& pair:p_->resources) {
        const auto& r=pair.second;
        const Id begin=tag;
        r.encode(r.value.get(),w,tag);
        if (tag<=begin) throw ArchiveError("resource writer did not advance chunk tag");
    }
    w.finish();
    return {w.identity(),std::move(stream).str()};
}

void Runtime::restore(std::istream& input,ReadLimits limits) {
    RuntimeState::Guard guard(*p_);
    p_->check(false);
    p_->managed();
    ArchiveReader r(input,limits);
    if (r.info().schema!=detail::runtime_schema || r.info().content!=p_->config.rules)
        throw ArchiveError("unsupported runtime archive or rules");
    if (r.expect(1).bytes!=16ULL+4ULL*p_->description.size()+8ULL*p_->resources.size())
        throw ArchiveError("runtime manifest size");
    const auto seed=r.integer<std::uint64_t>();
    if (r.integer<Id>()!=p_->description.size()) throw ArchiveError("schedule size mismatch");
    for (Id word:p_->description) if (word!=r.integer<Id>()) throw ArchiveError("system contract mismatch");
    if (r.integer<Id>()!=p_->resources.size()) throw ArchiveError("resource count mismatch");
    std::vector<Id> revisions;
    for (const auto& [id,res]:p_->resources) {
        if (id!=r.integer<Id>()) throw ArchiveError("resource id mismatch");
        const auto rev=r.integer<Id>();
        if (!rev || rev>res.revision) throw ArchiveError("unsupported resource revision "+std::to_string(id));
        revisions.push_back(rev);
    }
    r.end();
    auto pending=detail::Agenda::read(r);
    auto events=read_events(r,3,detail::max_commands);
    Id phase=UINT32_MAX,sequence=0;
    for (const auto& e:events) {
        if (phase!=e.phase) {phase=e.phase;sequence=0;}
        if (!r.info().tick || e.tick!=r.info().tick-1 || phase>=p_->plan.size() ||
            e.source!=p_->plan[phase]->spec.id || e.sequence!=sequence++)
            throw ArchiveError("invalid boundary event");
    }
    std::map<Id,detail::Ptr> staged;
    Id tag=4;
    for (const auto& pair:p_->resources) {
        const Id begin=tag;
        auto candidate=pair.second.decode(r,tag,revisions.at(staged.size()));
        if (!candidate || tag<=begin) throw ArchiveError("invalid decoded resource");
        staged.emplace_hint(staged.end(),pair.first,std::move(candidate));
    }
    r.finish();
    if (p_->restore_check) {
        const BoundaryView::Data data{*p_,r.info().tick,seed,pending,events,&staged};
        p_->restore_check(BoundaryView{data});
    }
    // The remainder is a no-throw commit. Nothing was borrowed from the
    // running world, even if decoding, validation or EOF checks failed.
    auto slot=staged.begin();
    for (auto& pair:p_->resources) pair.second.value.swap((slot++)->second);
    p_->inputs.clear();
    p_->agenda=std::move(pending);
    p_->published.swap(events);
    p_->config.seed=seed;
    p_->tick=r.info().tick;
    p_->complete=true;
    p_->stop.store(false);
    p_->boundary.store(p_->tick,std::memory_order_release);
}
void Runtime::restore(const RuntimeImage& image) {
    std::istringstream input(image.bytes(),std::ios::binary);
    restore(input);
}
ArchiveId RuntimeImage::save(const std::filesystem::path& path,WriteOptions options) const {
    return save_atomic(path,id_.info,[&](ArchiveWriter& w) {
        std::istringstream file(bytes_,std::ios::binary);
        ArchiveReader r(file,{UINT64_MAX,UINT32_MAX});
        std::array<std::byte,16384> buffer{};
        while (const auto chunk=r.next()) {
            w.begin(*chunk);
            while (r.remaining()) {
                auto part=std::span{buffer}.first(static_cast<std::size_t>(std::min<std::uint64_t>(
                    r.remaining(),buffer.size())));
                r.read(part);
                w.write(part);
            }
            r.end();
            w.end();
        }
        if (r.identity()!=id_) throw ArchiveError("damaged runtime image");
    },std::move(options));
}
} // namespace meridian
