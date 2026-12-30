#pragma once

#include "world_io.hpp"
#include "settlement_frame.hpp"
#include "commute.hpp"
#include "street_frame.hpp"
#include <meridian/publication.hpp>
#include <meridian/deadline.hpp>
#include <atomic>
#include <chrono>
#include <mutex>
#include <latch>
#include <thread>

namespace lab {
struct Motion {
    NodeId from, to;
    unsigned id;
    float phase, speed;
    bool queued;
    std::uint16_t rank{};
};
inline constexpr unsigned sample_trip=3642,ferry_trip=35'001;
// Found by meridian_capital_case. Internally both ids and edge-entry
// timestamps start at zero. A snapshot boundary counts completed steps.
inline constexpr unsigned capital_trip=34'232,capital_stop=310;
struct Follow {
    unsigned id=sample_trip;
    NodeId home{},target{};
    Tick start{},finish=UINT64_MAX,wait{};
    LinkId crossed=no_link;
    TicketId ticket{};
    std::optional<QueuePosition> queue{};
};
struct FerryFrame {
    struct Boat {
        Tick start{},end{};
        unsigned count{},id{};
    };
    std::array<Boat,2> sailing{};
    unsigned mode{},count{},aboard{};
    std::size_t waiting{};
    std::optional<Tick> next;
    // Two eastbound boats can overlap at most three ticks. Occupants
    // remain separate journeys even when drawn as one physical vessel.
    void add(const Journey& j,unsigned id,unsigned watched) {
        unsigned i=0;
        while (i<count && sailing[i].start!=j.entered) ++i;
        if (i==count) {
            require(count<sailing.size(),"unexpected concurrent sailings");
            ++count;
            sailing[i]={j.entered,j.due,0,id};
        }
        auto& trip=sailing[i];
        ++trip.count;
        ++aboard;
        if (id==watched) trip.id=id;
    }
};
struct TrafficFrame {
    Tick tick{},boundary{}; // visible step index, completed step count
    unsigned sent{}, arrived{};
    Traffic counts{};
    bool closed{},planned=true;
    Follow track;
    FerryFrame ferry;
    commute::Summary choice;
    Workshops::Team team;
    U64 generation{};
    std::uint64_t timely{},received{},late{};
    std::uint64_t digest{};
    std::vector<Motion> agents;
    struct Flow { unsigned moving{},waiting{}; };
    std::array<Flow,Crossing::nodes> flows{};
    regions::Census regions;
    daily::Observation local;
    std::optional<city::StreetFrame> capital;
    Clock::time_point published;
    double phase{};
    U32 speed{};
    double interpolation(Clock::time_point now) const noexcept {
        return std::clamp(phase+std::chrono::duration<double>(now-published).count()*10.*speed,0.,1.);
    }
};

// Pure extraction. The camera and the GPU have no way to alter an itinerary.
inline void extract(const Crossing& city, TrafficFrame& out, const Shipments* freight=nullptr,
                    unsigned watched=sample_trip,LinkId crossed=no_link,bool planned=true,
                    const regions::Fabric* districts=nullptr,const Workshops* work=nullptr,
                    const daily::Settlements* shifts=nullptr,U32 location=UINT32_MAX) {
    const auto& sim = city.transport;
    out.tick = sim.now() ? sim.now()-1 : 0;
    out.boundary=sim.now();
    out.sent = city.sent;
    out.arrived = city.delivered;
    out.counts = sim.counts();
    out.closed = city.blocked();
    out.digest = city.digest;
    out.planned=planned;
    out.choice={};
    out.team=work?work->describe(city,watched):Workshops::Team{};
    if (shifts) out.local.update(*shifts,location);
    else if (out.local) out.local={};
    if (districts) districts->describe(out.regions);
    else out.regions={};
    out.generation=0;
    out.ferry={};
    const auto& table=sim.timetable();
    if (!table.lines.empty()) {
        out.ferry.mode=table.routing==ServiceRouting::earliest?2u:1u;
        out.ferry.waiting=sim.queue_size(4);
        out.ferry.next=sim.next_departure(4,sim.now());
    }
    out.timely=freight?freight->on_time:0;
    out.received=freight?freight->received:0;
    out.late=freight?freight->late_count:0;
    const auto& local=city.local.at(watched);
    const auto* observed=sim.find(watched);
    const auto waiting=observed?observed->waited+
        (observed->stage==Stage::moving?0:out.tick-observed->ready):local.wait;
    const auto day=out.tick-out.tick%Crossing::cycle;
    const auto finish=local.finish>=day?local.finish:UINT64_MAX;
    out.track={watched,local.home,local.target,day+local.start,finish,
               observed || finish!=UINT64_MAX?waiting:0,
               watched==sample_trip?crossed:no_link,freight?freight->ticket(watched):0};
    if (observed && observed->stage==Stage::queued) out.track.queue=sim.queue_position(watched);
    if (!city.back && observed && observed->stage==Stage::moving && observed->link<6) out.track.crossed=observed->link;
    out.agents.clear();
    out.flows.fill({});
    if (city.back) return; // The detailed grid has its own immutable pose table.
    out.capital.reset();
    out.agents.reserve(Crossing::requests);
    const auto active = out.counts.total();
    for (unsigned id=0;id<out.sent && out.agents.size()<active;++id) {
        const auto* j = sim.find(id);
        if (!j) continue;
        NodeId to = j->node;
        float phase = 0, rate = 0;
        if (j->stage == Stage::moving) {
            to = sim.network().links()[j->link].to;
            if (out.ferry.mode && j->link==4) out.ferry.add(*j,id,watched);
            rate = 1.f/static_cast<float>(j->due-j->entered);
            phase = static_cast<float>(out.tick-j->entered)*rate;
        }
        if (j->stage == Stage::moving) ++out.flows[j->node].moving;
        else ++out.flows[j->node].waiting;
        const auto rank=j->stage==Stage::moving?0u:out.flows[j->node].waiting-1;
        out.agents.push_back({j->node,to,id,phase,rate,j->stage != Stage::moving,
            static_cast<std::uint16_t>(rank)});
    }
    require(out.agents.size()==out.counts.total(),"presentation lost an active journey");
    out.published = Clock::now();
}

// The live host and the timed offscreen comparison publish the same data.
inline void extract(const Scenario& world,TrafficFrame& out,unsigned watch=sample_trip,
                    LinkId crossed=no_link,bool planned=true,U32 location=UINT32_MAX,
                    city::StreetCapture* poses=nullptr) {
    extract(world.cities.front(),out,world.freight.empty()?nullptr:&world.freight.front(),
            watch,crossed,planned,world.districts.get(),world.workshops.get(),world.settlements.get(),location);
    if (!world.capital) return;
    require(poses && watch<Crossing::requests,"missing expanded street pose table");
    if (!out.capital) out.capital.emplace();
    auto& frame=*out.capital;
    auto& c=world.cities.front();
    auto& b=*c.back;
    const bool home=c.returning();
    frame.tick=static_cast<U32>(c.transport.now());
    frame.leg=home?1u:0u;
    frame.sent=home?b.sent:c.sent;
    frame.arrived=home?b.arrived:c.delivered;
    frame.disruption=planned;
    frame.closed=out.closed;
    frame.totals={};
    frame.watch=watch;
    frame.watched={};
    const auto day=out.tick-out.tick%Crossing::cycle;
    const Tick finish=home?b.timings[watch].finish:c.local[watch].finish;
    if (finish!=UINT64_MAX && finish>=day) {
        frame.watched.finish=static_cast<U32>(finish);
        frame.watched.wait=static_cast<U32>(home?b.timings[watch].wait:c.local[watch].wait);
    }
    const auto& team=out.team;
    frame.team={team.id,team.arrived,team.finish,team.due,team.forecast,team.value,team.target,out.track.ticket};
    poses->copy_active(world.capital->roads,c.transport,world.capital->roster,frame);
    // Track reports this leg. The attendance meter and receipts continue
    // to refer to the morning, even when the same id is walking home.
    out.sent=frame.sent;
    out.arrived=frame.arrived;
    if (home) {
        std::swap(out.track.home,out.track.target);
        out.track.start+=Crossing::return_at;
        out.track.finish=frame.watched.finish==UINT32_MAX?UINT64_MAX:frame.watched.finish;
    }
    auto moving=frame.find(watch);
    out.track.wait=moving?moving->waited:frame.watched.wait;
    out.published=frame.published;
}

// One lab host can publish either a light local replay or a complete
// multi-city benchmark. No memory for the large world until explicitly asked.
struct TrafficRun : SessionData {
    unsigned rows;
    std::unique_ptr<Crossing> local;
    std::unique_ptr<Shipments> local_stock;
    std::unique_ptr<Executor> pool;
    std::unique_ptr<commute::Rotation> rotation;
    std::unique_ptr<city::StreetCapture> poses;
    unsigned service_mode=0;
    void roll() {
        require(rotation!=nullptr,"no adaptive assignment");
        rotation->roll(local,local_stock);
        if (service_mode) local->ferry(service_mode);
    }
    explicit TrafficRun(bool closed,unsigned size,bool adapt=false,unsigned service=0,bool work=false,
                        bool shifts=false,bool basins=false,bool expanded=false)
        :rows(size),service_mode(size?0:service) {
        closure=closed;
        if (!rows) {
            require(!work && !shifts && !basins && !expanded,"shifts require a world");
            if (adapt) {
                rotation=std::make_unique<commute::Rotation>(local,local_stock);
            } else {
                local=std::make_unique<Crossing>(42);
                local_stock=std::make_unique<Shipments>();
            }
            if (service_mode) local->ferry(service_mode);
            return;
        }
        pool=std::make_unique<Executor>(4);
        world=std::make_unique<Scenario>();
        world->initialize(rows,cities,days,*pool,true,rows==geo::count*1000?2u:1u,work?1u:0u,shifts,basins,expanded);
        if (expanded) poses=std::make_unique<city::StreetCapture>(*world->capital);
        if (!closure) {
            for (const auto& event:world->calendar.snapshot())
                if (event.payload && (!expanded || event.source==0))
                    require(world->calendar.cancel(event)==1,"cannot cancel closure");
        }
    }
    const Crossing& city() const { return world?world->cities.front():*local; }
    void step() {
        if (world) world->step(*pool);
        else {
            const auto before=local->sent;
            const auto arrived=local->step(rotation?rotation->closure(closure):closure);
            local_stock->step(*local,before,arrived);
            if (rotation) rotation->advance(*local,*local_stock);
        }
        if (poses) return;
        const auto& transport=city().transport;
        if (transport.now()%Crossing::cycle==1) crossed=no_link;
        const auto* j=transport.find(sample_trip);
        if (j && j->stage==Stage::moving && j->link<6) crossed=j->link;
    }
    bool finished() const {
        if (rotation || service_mode) return city().transport.now()>=600 && city().delivered==Crossing::requests;
        return city().transport.now()==(world?days*Crossing::cycle:600);
    }
    void publish(TrafficFrame& out,unsigned watch,U32 location=UINT32_MAX) const {
        if (world) extract(*world,out,watch,crossed,closure,location,poses.get());
        else extract(city(),out,local_stock.get(),watch,crossed,closure);
        if (rotation) {
            out.choice=rotation->describe(watch);
            out.planned=rotation->closure(closure);
        }
        out.published=Clock::now();
    }
};

// Switching cameras never pauses, resets or edits the simulation.
class LiveTraffic {
    struct Profile {
        unsigned rows{},service{};
        bool closure=true,adaptive=false,work=false,shifts=false,basins=false,expanded=false;
        U32 boundary=1;
        U64 generation{};
        std::unique_ptr<TrafficRun> create() const {
            return std::make_unique<TrafficRun>(closure,rows,adaptive,service,work,shifts,basins,expanded);
        }
    };
    mutable std::mutex control_;
    Profile requested_;
    Profile profile() const {
        std::lock_guard lock(control_);
        return requested_;
    }
    template<class Change>
    bool change(Change edit) {
        std::lock_guard lock(control_);
        auto next=requested_;
        next.boundary=1;
        if (files_.busy() || !edit(next)) return false;
        ++next.generation;
        requested_=next;
        advancing_.store(0);
        return true;
    }
    std::atomic<bool> stop_{false};
    std::atomic<U32> advancing_{};
    std::atomic<unsigned> speed_{1},watched_{sample_trip},location_{UINT32_MAX};
    Publication<TrafficFrame> frames_;
    WorldFiles files_;
    std::mutex error_mutex_;
    std::exception_ptr error_;
    std::latch ready_{1};
    std::thread worker_;

    void run() {
        using namespace std::chrono_literals;
        bool started=false;
        try {
            auto active=profile();
            auto trial=active.create();
            // Publish tick zero before the host accepts input. A fast
            // renderer or a pause on launch must never see an empty stream.
            trial->step();
            require(frames_.publish([&](TrafficFrame& out){
                trial->publish(out,sample_trip);
                out.speed=speed_.load();
                out.generation=active.generation;
            }),"first traffic snapshot");
            started=true;
            ready_.count_down();
            FixedClock pacer(10);
            DeadlineWait waiter;
            auto last = Clock::now();
            unsigned showing=sample_trip,area=UINT32_MAX;
            auto earning=speed_.load();
            bool dirty=false;
            while (!stop_.load() || files_.busy()) {
                const auto now = Clock::now();
                const auto speed = speed_.load();
                pacer.accrue(std::chrono::duration_cast<std::chrono::nanoseconds>(now-last),earning);
                dirty=dirty || earning!=speed;
                earning=speed;
                last = now;
                if (auto next=profile();next.generation!=active.generation) {
                    active=next;
                    trial.reset();
                    trial=active.create();
                    // Explicit replay commands may ask for a first-day
                    // boundary. Run all preceding steps without wall-clock
                    // pacing. A camera move never enters this path.
                    for (U32 k=1;k<active.boundary;++k) {
                        if ((k&15)==1 && (stop_.load() || profile().generation!=active.generation)) break;
                        trial->step();
                        if (!(k&15)) advancing_.store(k);
                    }
                    if (profile().generation!=active.generation) continue;
                    last=Clock::now();
                    pacer = FixedClock(10);
                    pacer.accrue(100ms);
                }
                const auto due = std::min<Tick>(pacer.due(),16);
                if (due) {
                    for (Tick i=0;i<due;++i) {
                        if (trial->finished()) {
                            require(trial->city().delivered==Crossing::requests,"incomplete traffic cycle");
                            if (!trial->world) static_cast<void>(trial->local_stock->audit());
                            if (trial->rotation) {
                                trial->roll();
                            } else {
                                trial.reset();
                                trial=active.create();
                                last=Clock::now();
                            }
                        }
                        trial->step();
                    }
                    pacer.consume(due);
                }
                if (files_.pump(*trial,trial->pool.get(),[&](bool closed) {
                    std::lock_guard lock(control_);
                    active.closure=requested_.closure=closed;
                })) {
                    pacer=FixedClock(10);
                    last=Clock::now();
                    showing=UINT32_MAX;
                }
                const auto watch=watched_.load();
                const auto place=location_.load();
                dirty=dirty || due || watch!=showing || place!=area;
                if (dirty) {
                    if (frames_.publish([&](TrafficFrame& out){
                        trial->publish(out,watch,place);
                        out.generation=active.generation;
                        out.speed=earning;
                        out.phase=pacer.due()?1.:pacer.interpolation();
                        out.published=last;
                    })) {
                        showing=watch;
                        area=place;
                        dirty=false;
                    } else {
                        // A reader may hold all spare frames just as the
                        // user pauses. Retry even if no more steps are due.
                        waiter.until(Clock::now()+1ms);
                    }
                } else {
                    const auto pause = speed == 0 ? 16. : (1.-pacer.interpolation())*100./speed;
                    waiter.until(now + std::chrono::microseconds(
                        static_cast<std::int64_t>(std::min(pause,16.)*1000)));
                }
            }
        } catch (...) {
            std::lock_guard lock(error_mutex_);
            error_ = std::current_exception();
            if (!started) ready_.count_down();
        }
    }
public:
    LiveTraffic() : worker_([this]{run();}) { ready_.wait(); }
    ~LiveTraffic() { stop_.store(true); worker_.join(); }
    U64 skipped() const { return frames_.skipped(); }
    auto latest() {
        std::lock_guard lock(error_mutex_);
        if (error_) std::rethrow_exception(error_);
        return frames_.latest();
    }
    bool checkpoint(const std::filesystem::path& path,bool load) {
        std::lock_guard lock(control_);
        auto frame=frames_.latest();
        return requested_.rows && frame && frame->generation==requested_.generation &&
               frame->regions.population==requested_.rows &&
               static_cast<bool>(frame->team)==requested_.work &&
               static_cast<bool>(frame->local)==requested_.shifts &&
               static_cast<bool>(frame->capital)==requested_.expanded &&
               static_cast<bool>(frame->local.offsets)==requested_.basins && files_.submit(path,load);
    }
    FileState file_state() const { return files_.status(); }
    void restart() { change([](Profile&) { return true; }); }
    void observe_place(U32 district) noexcept { location_.store(district); }
    bool settlements() const { return profile().shifts; }
    bool weighted() const { return profile().basins; }
    bool expanded() const {return profile().expanded;}
    struct Replay {U32 step,goal;};
    Replay replay(U64 visible_generation) const {
        const auto target=profile();
        return target.generation==visible_generation?Replay{}:Replay{advancing_.load(),target.boundary};
    }
    bool capital_example(U32 rows=30'000'000) {
        if (rows<600'000 || rows>30'000'000 || rows%1000) return false;
        return change([&](Profile& p) {
            p.rows=rows;
            p.service=0;
            p.closure=p.work=p.shifts=p.basins=p.expanded=true;
            p.adaptive=false;
            p.boundary=capital_stop;
            watched_.store(capital_trip);
            speed_.store(0);
            location_.store(UINT32_MAX);
            return true;
        });
    }
    void population(unsigned rows,bool work=false,bool shifts=false,bool basins=false,bool expanded=false) {
        if ((rows && (rows<600'000 || rows>30'000'000 || rows%4)) || (work && !rows) ||
            (shifts && (!rows || rows%1000)) || (basins && !shifts) || (expanded && !work))
            throw std::invalid_argument("unsupported lab population");
        change([this,rows,work,shifts,basins,expanded](Profile& p) {
            if (p.rows==rows && p.work==work && p.shifts==shifts && p.basins==basins &&
                p.expanded==expanded) return false;
            p.rows=rows;
            p.work=work;
            p.shifts=shifts;
            p.basins=basins;
            p.expanded=expanded;
            location_.store(UINT32_MAX);
            p.adaptive=false;
            p.service=0;
            return true;
        });
    }
    unsigned population() const { return profile().rows; }
    bool workshops() const { return profile().work; }
    bool adaptive() const { return profile().adaptive; }
    bool toggle_adaptive() {
        return change([](Profile& p) {
            if (p.rows) return false;
            p.adaptive=!p.adaptive;
            return true;
        });
    }
    unsigned service() const { return profile().service; }
    bool cycle_ferry() {
        return change([](Profile& p) {
            if (p.rows) return false;
            p.service=(p.service+1)%3;
            return true;
        });
    }
    void toggle_closure() {
        change([&](Profile& p) {
            if (p.expanded) {
                auto view=frames_.latest();
                if (!view || view->generation!=p.generation || !view->capital) return false;
                // Compare the same first-day phase. A 360-day replay is a
                // separate offline benchmark, never a surprise UI action.
                p.boundary=static_cast<U32>(view->tick%Crossing::cycle)+1;
                speed_.store(0);
            }
            p.closure=!p.closure;
            return true;
        });
    }
    void watch(unsigned id) {
        if (id>=Crossing::requests) throw std::out_of_range("unknown trip");
        watched_.store(id);
    }
    void speed(unsigned rate) { speed_.store(rate); }
    unsigned speed() const { return speed_.load(); }
};
} // namespace lab
