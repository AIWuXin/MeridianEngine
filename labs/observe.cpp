#include "scene.hpp"
#include "quality.hpp"
#include "shift_panel.hpp"
#include "street_panel.hpp"
#include "comparison.hpp"
#include "allocation.hpp"
#include "allocation_audit.hpp"
#include "compact_allocation.hpp"
#include "ss_options.hpp"
#include "ss_clock.hpp"
#include "temporal.hpp"
#include "worker_placement.hpp"
#include <meridian/journal.hpp>
#include <meridian/scheduled.hpp>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <thread>

namespace {
using namespace lab;


struct Reference {
    fs::path directory, middle, end, saved;
    std::vector<std::uint64_t> trace;
    void check(const WindowReceipts& receipts,Tick moved) const {
        for (Tick offset=0;offset<moved;++offset) {
            const auto at=receipts.begin+offset;
            const auto expected=trace.at(at),actual=receipts.digest(offset);
            if (expected!=actual) {
                std::cerr<<"scenario=observe system=traffic seed="<<Population::seed
                         <<" boundary="<<at+1<<" field=trace expected="<<expected
                         <<" actual="<<actual<<'\n';
                throw std::runtime_error("window changed display history");
            }
        }
    }
    Reference() {
        auto now = static_cast<std::uint64_t>(Clock::now().time_since_epoch().count());
        directory = fs::current_path()/("meridian-compare-"+std::to_string(now));
        middle = directory/"tick-110.bin";
        end = directory/"tick-6000.bin";
        saved = directory/"async-110.bin";
        require(fs::create_directory(directory),"cannot reserve reference directory");
    }
    ~Reference() {
        std::error_code ec;
        fs::remove(middle,ec); fs::remove(end,ec); fs::remove(saved,ec); fs::remove(directory,ec);
    }
    void record(const Scenario& w,bool baseline) {
        const auto tick = w.calendar.now();
        std::uint64_t key = tick;
        for (auto& city : w.cities) {
            auto c = city.transport.counts();
            key = mix64(key + city.digest + city.hops);
            key = mix64(key + city.wait_total + city.delivered);
            if (city.back) {
                auto& home=*city.back;
                key=mix64(key+home.digest+mix64(home.wait+home.hops)+home.sent+home.arrived);
            }
            key = mix64(key + (c.queued << 32) + c.moving);
        }
        for (auto& freight:w.freight) key=mix64(key+freight.checksum+mix64(freight.received));
        if (w.districts) key=mix64(key+w.districts->signature());
        if (w.workshops) key=mix64(key+w.workshops->signature());
        if (w.settlements) {
            const auto& t=w.settlements->totals();
            const auto load=w.settlements->active();
            key=mix64(key+mix64(t.digest)+t.wait+mix64(t.hops)+t.changes);
            key=mix64(key+mix64(t.sent)+t.arrived+(U64{load.queued}<<32)+load.moving);
        }
        if (baseline) trace.push_back(key);
        else require(key == trace.at(static_cast<std::size_t>(tick-1)), "traffic trace changed");
    }
};

U32 visit(const Scenario& world) {
    if (!world.settlements) return UINT32_MAX;
    U32 best=UINT32_MAX,place=UINT32_MAX;
    for (auto& t:world.settlements->towns()) {
        const auto phase=t.place.phase;
        const auto d=phase>1478?phase-1478:1478-phase;
        if (d<best) { best=d; place=t.place.district; }
    }
    return place;
}

void pose(Camera& camera,const Frame& harbor,double progress,bool expanded=false) {
    const auto phase = progress*4;
    const auto crossing=expanded?city::street_focus({0,-62}):terrain::crossing_frame;
    if (phase<1.) {
        camera.focus(harbor);
        camera.set_zoom(IsoGrid{}.zoom_for(camera));
        Flight path(camera,crossing,3.5);
        path.sample(camera,phase);
    } else if (phase<2.) {
        camera.focus(crossing);
        if (expanded) {
            const auto amount=terrain::ramp(1.04,1.57,phase)-terrain::ramp(1.68,2.,phase);
            camera.set_zoom(3.5+amount*(city::grid.zoom_for(camera,64)-3.5));
        } else camera.set_zoom(2.15 + 1.35*std::cos((phase-1.)*Scene::tau*3));
    } else if (phase<3.) {
        camera.focus(crossing);
        camera.set_zoom(3.5);
        Flight path(camera,harbor,17.7);
        path.sample(camera,phase-2.);
    } else {
        camera.focus(harbor);
        camera.set_zoom(17.7 - (17.7-IsoGrid{}.zoom_for(camera))*
            terrain::ramp(3.,4.,phase));
    }
}

struct Panels {
    daily::ShiftPanel shifts;
    city::StreetPanel streets;
    U32 capital_frames{},people_frames{},queue_frames{};
};
double frame(Scene& scene,const TrafficFrame& data,double progress,bool dynamic,
           double seconds,double lead,Panels& panel,FrameTrace* trace=nullptr) {
    Stopwatch record;
    std::array<Camera,2> future{scene.camera,scene.camera};
    std::span<const Camera> path;
    if (dynamic) {
        const auto destination=data.local?Frame(scene.map.center(data.local.focus.district)):scene.shore;
        const auto detailed=data.capital.has_value();
        pose(scene.camera,destination,progress,detailed);
        pose(future[0],destination,std::fmod(progress+.5*lead,1.),detailed);
        pose(future[1],destination,std::fmod(progress+lead,1.),detailed);
        path=future;
    }
    scene.selected=data.team?(data.capital?Scene::street_id:Scene::trip_id)+data.track.id:0;
    if (data.team) require(data.team.time==data.boundary,"outdated job view");
    const auto limit=streaming::allowance(scene.camera.viewport());
    if (trace) trace->begin(scene.gpu);
    scene.render(seconds,limit.issue,limit.upload,&data,.5,path,nullptr,trace);
    if (data.capital && scene.camera.zoom()<5.3 &&
            length(scene.camera.frame().center()-terrain::crossing_frame.center())*scene.camera.radius()<2600.) {
        panel.shifts.invalidate();
        panel.streets.render(scene.gpu,scene.camera.viewport(),&*data.capital,data.track.id,8);
        ++panel.capital_frames;
        panel.people_frames+=scene.streets.accounted>0;
        panel.queue_frames+=scene.streets.queued>0;
    } else if (data.local) {
        panel.streets.invalidate();
        const auto street=scene.camera.zoom()<5.2 &&
            length(scene.camera.frame().center()-scene.map.center(data.local.focus.district))*
                scene.camera.radius()<1600.;
        panel.shifts.render(scene.gpu,scene.camera.viewport(),data.local,street,UINT32_MAX);
    }
    if (trace) trace->submit(scene.gpu,scene.city_layer.stats.detail);
    const auto submitted=record.ms();
    scene.gpu.wait();
    if (trace) trace->collect(scene.gpu);
    require(scene.gpu.stats().terrain_pages>0,"empty view");
    return submitted;
}

struct Pace {
    U32 hz=80,lanes=4,town_lanes=0,days=1,publish=80,inputs=1,budget=12'288;
    U32 audit_lanes=0;
    Methods methods{12,0};
    Temporal temporal{};
    bool uncapped=false,serve_selection=false;
    void configure(Scenario& world) const {
        methods.apply(world);
        if (temporal.flags) temporal.apply(world);
    }
    bool stress=false,wall_publish=false,recycle=false,registered=false;
    bench::Placement placement{};
    U32 ticks() const noexcept {return days*Population::period;}
    bool visible(U32 boundary) const noexcept {
        return boundary==ticks() || U64{boundary}*publish/hz!=U64{boundary-1}*publish/hz;
    }
    auto offset(U32 tick) const noexcept {
        return std::chrono::nanoseconds(U64{tick}*1'000'000'000/hz);
    }
};

void run(Reference& ref,const fs::path& art,unsigned n,unsigned cities,unsigned mode,U32 regional,U32 workshops,bool local,bool basins,Viewport size,bool expanded,bool retain,const Pace& pace) {
    static const std::array names{"headless","fixed","flight","restore+flight"};
    const U32 lanes = mode==0 ? 1u : pace.lanes;
    Execution dispatch(lanes,mode?pace.town_lanes:0,mode && pace.registered);
    auto& pool=dispatch.main;
    auto world = std::make_unique<Scenario>();
    world->initialize(n,cities,pace.days,pool,true,regional,workshops,local,basins,expanded);
    if (mode) pace.configure(*world);
    auto poses=expanded && mode?std::make_unique<city::StreetCapture>(*world->capital):nullptr;
    const auto location=visit(*world);
    Panels panel;
    std::unique_ptr<d3d11::Renderer> device;
    std::unique_ptr<Scene> view;
    if (mode) {
        d3d11::Config cfg{size,Scene::slots};
        device = std::make_unique<d3d11::Renderer>(cfg);
        view = std::make_unique<Scene>(*device,cfg.viewport,art,3);
        view->city_layer.reuse_detail=retain;
        view->camera.focus(terrain::crossing_frame);
        view->camera.set_zoom(3.5);
    }
    Samples frames,steps,visible;
    TrafficFrame out;
    std::cout << "mode=" << names[mode] << " lanes=" << lanes << std::flush;
    for (unsigned t=0;t<pace.ticks();++t) {
        Stopwatch timer;
        dispatch.step(*world);
        steps.add(timer.ms());
        ref.record(*world,!mode);
        if (t==109) {
            if (mode==0) save(*world,ref.middle);
            else compare(*world,ref.middle);
            if (mode==3) {
                std::ifstream input(ref.middle,std::ios::binary);
                ArchiveReader reader(input,{4ULL<<30,256});
                auto staged = Scenario::load(reader);
                compare(*staged,ref.middle);
                world = std::move(staged);
                pace.configure(*world);
                dispatch.attach(*world);
            }
        }
        if (view && (t<600 || t%24==0)) {
            Stopwatch snap;
            extract(*world,out,expanded?capital_trip:sample_trip,no_link,true,location,poses.get());
            visible.add(snap.ms());
            Stopwatch draw_timer;
            frame(*view,out,static_cast<double>(t%600)/599,mode>=2,t/80.,24./600,panel);
            frames.add(draw_timer.ms());
        }
    }
    auto key = world->audit(pace.days);
    if (!mode) save(*world,ref.end);
    else compare(*world,ref.end);
    std::cout << " checked_ticks="<<pace.ticks()<<" digest=" << key << '\n';
    if (world->districts) { world->districts->report(); std::cout<<'\n'; }
    if (world->workshops) world->workshops->report();
    if (world->settlements) world->settlements->report();
    dispatch.report(pace.ticks(),*world);
    steps.print("sim");
    visible.print("extract");
    frames.print("offscreen_frame");
    memory();
    std::cout << std::flush;
}

// Selection probes go through the same immutable presentation exchange as
// actual watched residents. Only the producer reads simulation data.
struct Observed : TrafficFrame {
    U32 probe=0;
    bool at_wait=false;
    Clock::time_point accepted{};
};
template<class Solver> void paced(Reference& ref,const fs::path& art,unsigned n,unsigned cities,U32 regional,U32 rate,bool compact,U32 jobs,U32 workshops,bool local,bool basins,Viewport size,bool expanded,bool profile,bool retain,const Pace& pace) {
    Stopwatch loading;
    const auto ticks=pace.ticks();
    ThreadTrace tasks(profile?ticks:0u);
    FrameTrace trace;
    const auto flags=pace.temporal;
    const bool windowed=flags.enabled(Temporal::windows);
    Execution dispatch(pace.lanes,pace.town_lanes,pace.registered,flags.enabled(Temporal::split),
                       flags.enabled(Temporal::flows),flags.policy(),pace.placement.setup());
    WindowReceipts receipts;
    auto& pool=dispatch.main;
    Scenario world;
    world.initialize(n,cities,pace.days,pool,true,regional,workshops,local,basins,expanded);
    pace.configure(world);
    const auto initialized=loading.ms();
    auto poses=expanded?std::make_unique<city::StreetCapture>(*world.capital):nullptr;
    const auto witness=expanded?capital_trip:sample_trip;
    const auto location=visit(world);
    Panels panel;
    d3d11::Config cfg{size,Scene::slots};
    d3d11::Renderer gpu(cfg);
    std::cout<<"adapter="<<gpu.adapter()<<'\n';
    Scene view(gpu,cfg.viewport,art,3);
    view.city_layer.reuse_detail=retain;
    Stopwatch startup;
    pose(view.camera,view.shore,.25,expanded);
    require(view.prime_terrain(),"initial ground exceeds cache budget");
    const auto prime_ms=startup.ms();
    const auto initial=view.stream.stats();
    std::cout<<"prime_ms="<<prime_ms<<" initial_pages="<<initial.loaded
             <<" initial_inherited="<<initial.inherited<<" initial_fallbacks="<<initial.fallbacks
             <<" initial_active="<<initial.pending<<std::endl;
    // Optional next-day proposals. Modes 1/2 prepare ahead of timing.
    // Modes 3-12 include input preparation on the scheduled worker.
    // 4-9 use identical scattered choices with generic, compact heap,
    // SSE2, AVX2, packed and separate block cutoffs respectively.
    // Scratch is a deterministic function of the fixture and proposal
    // count, not part of the current day's authoritative archive.
    std::unique_ptr<Solver> plans;
    auto prepare=[jobs](U32 rows,bool wide,Executor& workers) {
        if constexpr (std::is_same_v<Solver,Matching>) return Matching(allocation::fixture(rows,wide,workers));
        else {
            using Order=allocation::Compact::Order;
            const auto method=jobs==13?Order::partial:jobs==12?Order::hot:jobs==10?Order::detached:(jobs==9 || jobs==11)?Order::separate:jobs==8?Order::packed:
                              jobs==7?Order::wide:jobs==6?Order::simd:Order::heap;
            return allocation::Compact(rows,wide,workers,method);
        }
    };
    const auto budget=pace.budget;
    Samples assignment;
    assignment.data.reserve(ticks);
    const bool scattered=jobs==2 || jobs>=4;
    // A finished plan stays private until the same due boundary, even if
    // its optional audit also finishes early. The worker never prints a
    // result or updates a published choice. Exceptions propagate at due.
    struct Completed {
        Solver plan;
        std::optional<allocation::Audit> receipt;
        double setup,compute,worker,audit;
        bool recycled;
        U32 slices;
    };
    U32 observed_ready=0;
    struct AllocationTime {U32 due,observed;double setup,commit,audit,compute,worker,checked,release;
        bool recycled;U32 slices;MatchStats outcome;};
    std::vector<AllocationTime> allocations;
    if (jobs) require(n%4000==0,"allocation requires groups of 4000");
    if (jobs && jobs<3) {
        Stopwatch start;
        plans=std::make_unique<Solver>(prepare(n,scattered,pool));
        std::cout<<"assignment_mode="<<jobs<<" proposals_per_tick="<<budget
                 <<" setup_ms="<<start.ms()<<" reserved_bytes="<<plans->storage_bytes()<<std::endl;
    }
    Publication<Observed> ring;
    // Render the initial, populated world while its clock is still stopped.
    // This is one real frame, reported separately. It consumes no scheduled
    // step, no forecast beyond the ordinary path, and no timed frame slot.
    {
        Stopwatch start;
        require(ring.publish([&](TrafficFrame& out){
            extract(world,out,witness,no_link,true,location,poses.get());
        }),"cannot publish initial state");
        auto first=ring.latest();
        require(first && !first->boundary && !world.calendar.now(),"initial step was consumed");
        const auto extraction=start.ms();
        const auto submission=frame(view,*first,.25,true,0.,.4/25.,panel);
        const auto cost=start.ms();
        std::cout<<"initial_tick="<<first->boundary<<" initial_extract_ms="<<extraction
                 <<" initial_record_ms="<<submission<<" initial_frame_ms="<<cost-extraction
                 <<" load_to_frame_ms="<<loading.ms()<<" initial_sprites="<<gpu.stats().instances
                 <<std::endl;
        panel.capital_frames=panel.people_frames=panel.queue_frames=0;
    }
    std::atomic<bool> done{false};
    std::atomic<bool> stepped{false};
    std::atomic<U32> requested{0};
    std::exception_ptr error;
    Samples sim,frame_times,late,rush_frames,during_save,during_frames;
    sim.data.reserve(ticks); late.data.reserve(ticks); frame_times.data.reserve(4500);
    std::atomic<bool> writing=false;
    std::atomic<U64> bytes{0};
    struct StepCost { U64 tick,bytes; double tick_ms,extract_ms,all_ms; };
    struct DrawCost { U64 slot,tick,bytes; U32 instances; double record_ms,wait_ms,all_ms; };
    std::vector<StepCost> slow_steps;
    std::vector<DrawCost> slow_frames;
    Samples tick,extract_ms,record,wait_gpu;
    Samples opening,later;
    opening.data.reserve(60);
    later.data.reserve(4500);
    U64 reused=0,initial_reused=0,initial_uploads=0,initial_issued=0;
    slow_steps.reserve(ticks); slow_frames.reserve(4500);
    tick.data.reserve(ticks); extract_ms.data.reserve(ticks);
    record.data.reserve(4500); wait_gpu.data.reserve(4500);
    double captured_ms=0,issued_ms=0,completed_ms=0,join_ms=0;
    double advance_ms=0,advance_cpu_ms=0;
    std::vector<double> day_ends;
    std::vector<std::size_t> day_stops{0};
    day_ends.reserve(pace.days);
    U32 emitted=0,wait_calls=0,verified=0;
    U32 staged_views=0,wait_published=0;
    double stage_ms=0,echo_ms=0;
    double pacing_ms=0;
    Samples engine,real_lag;
    engine.data.reserve(ticks);
    real_lag.data.reserve(ticks);
    std::uint64_t completed_at=0;
    DeadlineWait waiter;
    const auto flight_seconds=pace.stress?std::min(25.,static_cast<double>(ticks)/pace.hz):25.;
    const auto budget_ms=pace.uncapped?0.:1000./pace.hz;
    bench::OnCores render_affinity(pace.placement.drawing);
    const auto cpu_start=bench::cpu_ms();
    const auto t0 = Clock::now();
    std::jthread producer([&](std::stop_token stop) {
        try {
            bench::OnCores simulation_affinity(pace.placement.owner);
            DeadlineWait sim_waiter;
            AsyncSaver saver;
            std::unique_ptr<ScheduledTask<Completed>> scheduled;
            Stopwatch capture;
            auto finish=[&] {
                Stopwatch join;
                const auto id=saver.join();
                join_ms=join.ms();
                completed_ms=capture.ms();
                completed_at=world.calendar.now();
                writing.store(false);
                require(id.info.tick==110,"wrong background file tick");
            };
            // Retain only the presentation for both selectable residents
            // at the *last committed* pre-deadline boundary. Nothing here
            // can expose the unfinished assignment or a future world.
            std::unique_ptr<std::array<TrafficFrame,2>> previous;
            if (pace.serve_selection) previous=std::make_unique<std::array<TrafficFrame,2>>();
            U32 applied=0;
            U32 echoed=0;
            U64 last_slot=0;
            Clock::time_point accepted{};
            auto throttle=[&](Clock::time_point target) {
                Stopwatch scheduled_wait;
                sim_waiter.until(target);
                const auto spent=scheduled_wait.ms();
                pacing_ms+=spent;
                ++wait_calls;
                return spent;
            };
            for (unsigned i=0; i<ticks && !stop.stop_requested(); ++i) {
                Clock::time_point target{};
                if (!pace.uncapped && !windowed) {
                    target=t0+pace.offset(i);
                    throttle(target);
                }
                const auto input=requested.load();
                if (input!=applied) {
                    applied=input;
                    accepted=Clock::now();
                }
                if (profile) tasks.begin();
                Stopwatch elapsed;
                if (jobs>=3 && i%Population::period==0) {
                    observed_ready=0;
                    const auto due=i+Population::period;
                    scheduled=std::make_unique<ScheduledTask<Completed>>(i,due,
                        [&,n,scattered,due,storage=std::move(plans)](WorkPermit& credit) mutable {
                            Stopwatch start;
                            bench::OnCores worker_affinity(pace.placement.allocation);
                            const bool recycled=bool(storage);
                            auto plan=[&] {
                                Executor generation(pace.inputs,pace.placement.setup());
                                if constexpr (std::is_same_v<Solver,allocation::Compact>) {
                                    if (storage) {
                                        storage->restart(scattered,generation);
                                        return std::move(*storage);
                                    }
                                }
                                require(!storage,"invalid previous plan");
                                return prepare(n,scattered,generation);
                            }();
                            const auto setup=start.ms();
                            double compute_ms=0;
                            U32 slices=0;
                            while (!plan.finished() && credit.acquire()) {
                                Stopwatch slice;
                                plan.advance(budget);
                                assignment.add(slice.ms());
                                compute_ms+=assignment.data.back();
                                ++slices;
                            }
                            std::optional<allocation::Audit> receipt;
                            double audit=0;
                            if (plan.finished() && due<ticks && pace.audit_lanes && !credit.cancelled()) {
                                Stopwatch check;
                                if (pace.audit_lanes==1) receipt=allocation::inspect(plan,scattered);
                                else {
                                    Executor verifier(pace.audit_lanes,pace.placement.setup());
                                    receipt=jobs>=11?allocation::inspect_extrema(plan,scattered,verifier):
                                                     allocation::inspect_parallel(plan,scattered,verifier);
                                }
                                audit=check.ms();
                            }
                            return Completed{std::move(plan),receipt,setup,compute_ms,start.ms(),audit,recycled,slices};
                        });
                }
                if (previous && i%Population::period==Population::period-1) {
                    Stopwatch staging;
                    for (U32 pick=0;pick<2;++pick) {
                        auto& saved=(*previous)[pick];
                        extract(world,saved,witness^pick,no_link,true,location,poses.get());
                        require(saved.boundary==i,"wrong retained view boundary");
                        ++staged_views;
                    }
                    stage_ms+=staging.ms();
                }
                Stopwatch simulation;
                U32 moved=1;
                if (windowed) {
                    // No grant, save, publication or midnight is crossed.
                    // Private receipts keep *all* intermediate trace keys.
                    auto limit=std::min(flags.width,Population::period-i%Population::period);
                    if (i<110) limit=std::min(limit,110-i);
                    moved=static_cast<U32>(dispatch.runtime->window(world,limit,nullptr,{},false,&receipts).steps);
                    require(moved && moved<=limit,"invalid observed commit");
                    i+=moved-1;
                } else dispatch.step(world);
                engine.add(simulation.ms());
                // Never grant a worker credit, publish a frame or accept
                // the next input ahead of the last tick's scheduled start.
                double slept=0;
                if (windowed && !pace.uncapped) {
                    target=t0+pace.offset(i);
                    slept=throttle(target);
                }
                if (scheduled) {
                    if (!observed_ready && scheduled->ready()) observed_ready=i+1;
                    Stopwatch commit;
                    auto publish_selection=[&] {
                        const auto request=requested.load();
                        if (request==echoed) return;
                        Stopwatch echo;
                        if (request!=applied) {
                            applied=request;
                            accepted=Clock::now();
                        }
                        const auto& saved=(*previous)[applied&1u];
                        require(saved.boundary==i && scheduled->due()==i+1,"uncommitted presentation");
                        if (ring.publish([&](Observed& out) {
                            static_cast<TrafficFrame&>(out)=saved;
                            out.at_wait=true;
                            out.probe=applied;
                            out.accepted=accepted;
                        })) {
                            ++wait_published;
                            ++emitted;
                            echoed=applied;
                        }
                        echo_ms+=echo.ms();
                    };
                    auto result=previous?scheduled->advance_wait(i+1,std::chrono::milliseconds(4),publish_selection):
                                         scheduled->advance(i+1);
                    if (result) {
                        require(i+1==scheduled->due() && result->plan.finished(),"early or incomplete plan publication");
                        const bool checked=pace.audit_lanes && i+1<ticks;
                        require(result->receipt.has_value()==checked,"missing or premature validation");
                        require(result->recycled==(pace.recycle && i+1>Population::period),"invalid storage reuse");
                        plans=std::make_unique<Solver>(std::move(result->plan));
                        const auto outcome=plans->stats();
                        const auto scheduled_commit=commit.ms();
                        double audit=0,release=0;
                        if (i+1<ticks) {
                            Stopwatch check;
                            if (checked) result->receipt->print();
                            else allocation::audit(*plans,scattered);
                            audit=check.ms();
                            if (!pace.recycle) {
                                Stopwatch free_plan;
                                plans.reset();
                                release=free_plan.ms();
                            }
                        }
                        allocations.push_back({i+1,observed_ready,result->setup,scheduled_commit,
                            audit,result->compute,result->worker,result->audit,release,result->recycled,result->slices,outcome});
                    }
                } else if (plans && !plans->finished()) {
                    Stopwatch slice;
                    plans->advance(budget);
                    assignment.add(slice.ms());
                }
                const auto after_tick=elapsed.ms()-slept;
                // A logical-time publication can stall for many refreshes
                // in a rush and overproduce when the clock catches up.
                // The optional wall clock affects only the display copy.
                // Aim for the middle of each interval, and echo a new
                // selection as soon as its first complete boundary exists.
                bool publish=pace.visible(i+1);
                U64 slot=0;
                if (pace.wall_publish) {
                    const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-t0);
                    slot=(static_cast<U64>(ns.count())*pace.publish+500'000'000)/1'000'000'000;
                    publish=slot>last_slot || echoed!=applied || i+1==ticks;
                }
                if (publish) {
                    if (ring.publish([&](Observed& out){
                        extract(world,out,witness^(applied&1u),no_link,true,location,poses.get());
                        out.at_wait=false;
                        out.probe=applied;
                        out.accepted=accepted;
                    })) {
                        ++emitted;
                        echoed=applied;
                        last_slot=slot;
                    }
                }
                const auto out_ms=elapsed.ms()-slept-after_tick;
                if (i==109) {
                    capture=Stopwatch{};
                    auto version=std::make_shared<const Scenario::Frozen>(world.snapshot(&pool));
                    captured_ms=capture.ms();
                    WriteOptions tuning;
                    if (compact) tuning.packing=ArchivePacking::compact;
                    if (rate) {
                        tuning.bytes_per_second=rate>1?U64{rate}<<20:0;
                        tuning.progress=[&](U64 written){ bytes.store(written,std::memory_order_relaxed); };
                    }
                    require(saver.submit(ref.saved,version->header,
                        [version,mask=pace.placement.writer](ArchiveWriter& out){
                            bench::OnCores place_writer(mask);
                            version->save(out);
                        },std::move(tuning)),
                        "cannot submit capture");
                    issued_ms=capture.ms();
                    writing.store(true);
                } else if (saver.pending()) {
                    during_save.add(elapsed.ms()-slept);
                    if (saver.ready()) finish();
                }
                sim.add(elapsed.ms()-slept);
                tick.add(after_tick); extract_ms.add(out_ms);
                slow_steps.push_back({i,bytes.load(),after_tick,out_ms,sim.data.back()});
                if (!pace.uncapped) late.add(std::chrono::duration<double,std::milli>(Clock::now()-target).count());
                if (profile) tasks.add(i,after_tick,after_tick+out_ms,late.data.back());
                if (windowed) ref.check(receipts,moved);
                else ref.record(world,false);
                verified+=moved;
                const auto finished=Clock::now();
                if (!pace.uncapped) real_lag.add(std::max(0.,std::chrono::duration<double,std::milli>(
                    finished-(t0+pace.offset(i+1))).count()));
                if ((i+1)%Population::period==0) {
                    day_stops.push_back(engine.data.size());
                    day_ends.push_back(std::chrono::duration<double,std::milli>(finished-t0).count());
                }
            }
            advance_ms=std::chrono::duration<double,std::milli>(Clock::now()-t0).count();
            advance_cpu_ms=bench::cpu_ms()-cpu_start;
            stepped.store(true);
            if (saver.pending()) finish();
        } catch (...) { error = std::current_exception(); }
        done.store(true);
    });
    U64 presented = 0, missed = 0, key = 0, fallback=0, budget_limited=0, missing_snapshot=0;
    U64 missed_saving=0,census_frames=0,with_links=0,empty_census=0;
    U32 peak_bins=0,peak_sprites=0;
    U64 peak_agents=0;
    U32 work_frames=0,street_frames=0;
    Samples to_boundary,to_gpu,to_committed;
    U32 confirmed_wait=0;
    Tick held_at=0;
    std::vector<Clock::time_point> served;
    U32 issued=0,confirmed=0;
    auto sent=t0,next_probe=t0+std::chrono::milliseconds(13);
    // The initial snapshot (boundary zero) was already drawn before t0.
    // Rendering it again counts as a frame, but not as new world data.
    U64 fresh=0,last_boundary=0;
    auto last_update=t0;
    double longest_gap_ms=0;
    auto ms=[](auto delta){return std::chrono::duration<double,std::milli>(delta).count();};
    GroundQuality quality;
    U64 saving_peak=0,saving_samples=0;
    while (!done.load()) {
        const auto now=Clock::now();
        const auto elapsed = std::chrono::duration<double>(now-t0).count();
        if (pace.stress && issued==confirmed && now>=next_probe && !stepped.load()) {
            sent=now;
            requested.store(++issued);
            next_probe=now+std::chrono::milliseconds(100);
        }
        auto read = ring.latest();
        if (read) {
            const bool saving=writing.load();
            if (saving && pace.stress) {
                PROCESS_MEMORY_COUNTERS counters{};
                if (GetProcessMemoryInfo(GetCurrentProcess(),&counters,sizeof(counters))) {
                    ++saving_samples;
                    saving_peak=std::max<U64>(saving_peak,counters.WorkingSetSize);
                }
            }
            Stopwatch watch;
            // Start at the busy crossing. The first timed descent now
            // overlaps the actual burst, closure and background copy.
            const auto cpu=frame(view,*read,std::fmod(.25+elapsed/flight_seconds,1.),true,elapsed,.4/flight_seconds,
                panel,profile?&trace:nullptr);
            const auto all=watch.ms();
            const auto rendered=Clock::now();
            require(read->boundary>=last_boundary,"presentation moved backwards");
            if (read->boundary>last_boundary) {
                ++fresh;
                longest_gap_ms=std::max(longest_gap_ms,ms(rendered-last_update));
                last_boundary=read->boundary;
                last_update=rendered;
            }
            if (!served.empty() && read->boundary>held_at) {
                for (auto when:served) to_committed.add(ms(rendered-when));
                served.clear();
            }
            if (read->probe>confirmed) {
                require(read->probe==issued && read->track.id==(witness^(issued&1u)) &&
                        read->accepted>=sent,"invalid selection echo");
                confirmed=issued;
                to_boundary.add(ms(read->accepted-sent));
                to_gpu.add(ms(rendered-sent));
                if (read->at_wait) {
                    require(pace.serve_selection && read->boundary%Population::period==Population::period-1,
                            "invalid retained frame");
                    held_at=read->boundary;
                    served.push_back(sent);
                    ++confirmed_wait;
                } else if (pace.serve_selection) to_committed.add(ms(rendered-sent));
            }
            work_frames+=view.team_visible;
            if (read->local && !read->local.trips.empty() && view.camera.zoom()<5.2 &&
                length(view.camera.frame().center()-view.map.center(location))*view.camera.radius()<1600.
                && view.represented) ++street_frames;
            record.add(cpu);
            wait_gpu.add(all-cpu);
            slow_frames.push_back({presented,read->tick,bytes.load(),gpu.stats().instances,cpu,all-cpu,all});
            if (saving) during_frames.add(watch.ms());
            const auto pages=view.stream.stats();
            if (view.map.visible) {
                ++census_frames;
                with_links+=view.map.connections>0;
                empty_census+=view.map.drawn==0;
                peak_bins=std::max(peak_bins,view.map.drawn);
            }
            fallback+=pages.fallbacks>0;
            budget_limited+=pages.budget_limited>0;
            frame_times.add(watch.ms());
            reused+=view.city_layer.stats.reused;
            if (presented<60) {
                opening.add(frame_times.data.back());
                initial_reused+=view.city_layer.stats.reused;
                initial_uploads+=gpu.stats().uploaded_bytes;
                initial_issued+=gpu.stats().instances;
            } else later.add(frame_times.data.back());
            if (read->tick < 200) {
                rush_frames.add(frame_times.data.back());
                peak_sprites=std::max(peak_sprites,gpu.stats().instances);
                peak_agents=std::max<U64>(peak_agents,read->capital?read->capital->active.size():read->agents.size());
            }
            key = read.sequence();
            // Diagnostic CPU time is reported separately. It still consumes
            // real wall time in the frame-slot schedule.
            quality.sample(view.camera,view.stream,elapsed);
        } else ++missing_snapshot;
        ++presented;
        auto target = t0+std::chrono::microseconds(presented*1'000'000/60);
        while (Clock::now()>target) {
            ++missed;
            missed_saving+=writing.load();
            ++presented;
            target = t0+std::chrono::microseconds(presented*1'000'000/60);
        }
        waiter.until(target);
    }
    producer.join();
    if (error) std::rethrow_exception(error);
    const auto stop_time=Clock::now();
    const auto seconds=std::chrono::duration<double>(stop_time-t0).count();
    longest_gap_ms=std::max(longest_gap_ms,ms(stop_time-last_update));
    const auto commits=engine.data.size();
    require(world.calendar.now()==ticks && verified==ticks && advance_ms>0 &&
            (windowed?commits<ticks:commits==ticks),"incomplete paced run");
    std::cout<<std::fixed<<std::setprecision(6);
    require(wait_calls==(pace.uncapped?0:commits),"wrong simulation limiter");
    std::cout<<"limiter="<<(pace.uncapped?"none":"deadline")<<" wait_calls="<<wait_calls
             <<" pacing_ms="<<pacing_ms<<" camera_seconds="<<flight_seconds
             <<" render_waits="<<frame_times.data.size()<<" compared_boundaries="<<verified<<'\n';
    if (windowed) {
        const auto stats=dispatch.runtime->stats().windows;
        std::cout<<"display_commits="<<commits<<" width="<<flags.width<<" singles="<<stats.singles
                 <<" ranges="<<stats.ranges<<" range_ticks="<<stats.range_ticks
                 <<" batched_calls="<<stats.bulk_calls<<" batched_ticks="<<stats.batch_ticks<<'\n';
    }
    Stopwatch final_state;
    std::cout << "mode=paced compact="<<compact<<" buffered="<<(rate!=0)<<" save_mib_s="<<(rate>1?rate:0)
               <<" lanes="<<pace.lanes<<" target_ticks_hz="<<(pace.uncapped?0:pace.hz)<<" target_frames_hz=60 elapsed_s=" << seconds
              << " high_resolution=" << waiter.high_resolution() << " last_read_sequence=" << key << " skipped_publications=" << ring.skipped()
              << " missed_frame_slots=" << missed << " frame_slots="<<presented<<" digest=" << world.audit(pace.days);
    compare(world,ref.end);
    std::cout<<" final_state_ms="<<final_state.ms()<<'\n';
    require(!missing_snapshot && frame_times.data.size()+missed==presented,"empty frame or lost slot");
    const auto simulation_slots=std::min(presented,static_cast<U64>(std::ceil(advance_ms*60./1000)));
    const auto simulation_missed=simulation_slots-static_cast<U64>(std::count_if(slow_frames.begin(),
        slow_frames.end(),[&](const auto& f){return f.slot<simulation_slots;}));
    std::cout<<"paced_ticks="<<ticks<<" initialize_ms="<<initialized<<" advance_ms="<<advance_ms
             <<" advance_cpu_ms="<<advance_cpu_ms<<" actual_hz="<<ticks*1000./advance_ms
             <<" with_save_drain_hz="<<ticks/seconds<<" publish_hz="<<pace.publish
             <<" published="<<emitted<<" frames="<<frame_times.data.size()
             <<" fresh_frames="<<fresh<<" repeat_frames="<<frame_times.data.size()-fresh
             <<" longest_gap_ms="<<longest_gap_ms<<" last_boundary="<<last_boundary
             <<" displayed_fps="<<static_cast<double>(frame_times.data.size())/seconds
             <<" full_slots_before_end="<<simulation_slots<<" missed_before_end="<<simulation_missed
              <<" target_step_ms="<<budget_ms;
    if (!pace.uncapped) std::cout<<" final_lag_ms="<<real_lag.data.back();
    std::cout<<'\n';
    // Report actual wall intervals, including any catch-up, mandatory
    // validation or waiting at midnight. Use the exact aggregate endpoint.
    if (pace.stress) {
        require(day_ends.size()==pace.days && day_stops.size()==pace.days+1,"lost daily timing");
        day_ends.back()=advance_ms;
        for (U32 day=0;day<pace.days;++day) {
            const auto end=(day+1)*Population::period;
            const auto begin=day_stops[day],stop=day_stops[day+1];
            const auto wall=day_ends[day]-(day?day_ends[day-1]:0.);
            const auto cost=[&](const Samples& s) {
                return std::accumulate(s.data.begin()+begin,s.data.begin()+stop,0.);
            };
            std::cout<<"paced_day="<<day+1<<" day_boundary="<<end<<" day_wall_ms="<<wall
                     <<" day_hz="<<Population::period*1000./wall<<" day_engine_ms="<<cost(engine)
                      <<" day_publication_ms="<<cost(extract_ms)<<" day_commits="<<stop-begin;
            if (!pace.uncapped) std::cout<<" day_end_lag_ms="<<real_lag.data[stop-1];
            std::cout<<'\n';
        }
    }
    if (pace.stress) {
        std::cout<<"probe=resident_selection issued="<<issued<<" confirmed="<<confirmed
                 <<" pending="<<issued-confirmed<<" pending_ms="<<(issued==confirmed?0.:ms(stop_time-sent))
                 <<" end=gpu_wait\n";
        to_boundary.print("input_to_boundary");
        to_gpu.print("input_to_render");
        if (pace.serve_selection) {
            require(staged_views==2*pace.days && confirmed_wait<=wait_published &&
                    served.size()+to_committed.data.size()==confirmed,"stale presentation count");
            std::cout<<"selection_views="<<staged_views<<" held_published="<<wait_published
                     <<" held_rendered="<<confirmed_wait<<" stage_ms="<<stage_ms<<" echo_ms="<<echo_ms
                     <<" next_pending="<<served.size()<<" next_pending_max_ms="
                     <<(served.empty()?0.:ms(stop_time-served.front()))<<'\n';
            if (!to_committed.data.empty()) to_committed.print("input_to_committed_frame");
        }
    }
    engine.print(windowed?"paced_commit":"paced_engine");
    if (!pace.uncapped) real_lag.print("paced_deadline_lag");
    if (world.workshops) {
        std::cout<<"team_frames="<<work_frames<<" watch_id="<<witness<<'\n';
        require(work_frames>0,"no job indicator");
        world.workshops->report();
    }
    if (world.settlements) {
        world.settlements->report();
        std::cout<<"observed_district="<<location<<" street_frames="<<street_frames<<'\n';
    }
    if (expanded) {
        require(panel.capital_frames && panel.people_frames && panel.queue_frames,"empty expanded street frames");
        std::cout<<"capital_frames="<<panel.capital_frames<<" riders_visible="<<panel.people_frames
                 <<" queues_visible="<<panel.queue_frames<<" homeward_arrived="<<world.cities[0].back->arrived
                 <<" capital_plan="<<world.capital->roster<<'\n';
    }
    quality.report();
    const auto cache=view.stream.cache_stats();
    std::cout<<"cache_capacity="<<cache.capacity<<" retained="<<cache.pages<<" retained_bytes="<<cache.bytes
             <<" ram_hits="<<cache.hits<<" ram_misses="<<cache.misses
             <<" ram_replaced="<<cache.replaced<<" ram_invalid="<<cache.invalidated<<'\n';
    dispatch.report(ticks,world);
    pace.temporal.report(world);
    Stopwatch validation;
    const auto canonical=compare_file(ref.saved,ref.middle,compact);
    const auto decode_ms=validation.ms();
    double recovery_ms=0;
    if (pace.registered) {
        Stopwatch recovery;
        ArchiveInput input(ref.saved);
        ArchiveReader reader(input,{4ULL<<30,256});
        auto recovered=Scenario::load(reader);
        pace.configure(*recovered);
        recovery_ms=recovery.ms();
        require(recovered->calendar.now()==110,"recovery tick mismatch");
        std::cout<<"recovery_ms="<<recovery_ms<<" validation_ms="<<decode_ms;
        compare(*recovered,ref.middle);
        std::cout<<'\n';
    }
    if (pace.stress) std::cout<<"saving_peak_bytes="<<saving_peak<<" saving_samples="<<saving_samples<<'\n';
    std::cout<<"checkpoint_byte_equal="<<canonical<<" physical_bytes="<<fs::file_size(ref.saved)<<" tick=110 capture_ms="<<captured_ms
             <<" capture_submit_ms="<<issued_ms<<" finish_seen_ms="<<completed_ms
             <<" completed_at_tick="<<completed_at<<" save_join_ms="<<join_ms
             <<" missed_slots_while_saving="<<missed_saving
             <<" empty_snapshot_slots="<<missing_snapshot<<" fallback_frames="<<fallback
             <<" limited_frames="<<budget_limited<<" forecast_hits="<<view.stream.stats().forecast_hits<<'\n';
    std::cout<<"rush_peak_active_trips="<<peak_agents<<" rush_peak_sprites="<<peak_sprites
             <<" initial_pose=crossing\n";
    std::cout<<"census_frames="<<census_frames<<" peak_bins="<<peak_bins<<" empty_census="<<empty_census
             <<" frames_with_links="<<with_links<<'\n';
    if (!pace.uncapped && !windowed) std::cout << "over_sim_budget=" << std::count_if(sim.data.begin(),sim.data.end(),
        [budget_ms](double t) {return t>budget_ms;})
        <<" late_sim_completions="<<std::count_if(late.data.begin(),late.data.end(),
        [budget_ms](double t) {return t>budget_ms;}) << '\n';
    if (rate) require(bytes.load()==fs::file_size(ref.saved),"missing write progress");
    auto longer=[](const auto& a,const auto& b){return a.all_ms>b.all_ms;};
    std::sort(slow_steps.begin(),slow_steps.end(),longer);
    std::sort(slow_frames.begin(),slow_frames.end(),longer);
    if (slow_steps.size()>6) slow_steps.resize(6);
    if (slow_frames.size()>6) slow_frames.resize(6);
    for (auto& s:slow_steps)
        std::cout<<(windowed?"commit_last_step=":"step_index=")<<s.tick<<" total_ms="<<s.all_ms<<" simulation_ms="<<s.tick_ms
                 <<" publish_ms="<<s.extract_ms<<" save_bytes="<<s.bytes<<'\n';
    for (auto& r:slow_frames)
        std::cout<<"frame_slot="<<r.slot<<" snapshot="<<r.tick<<" total_ms="<<r.all_ms
                 <<" record_ms="<<r.record_ms<<" gpu_wait_ms="<<r.wait_ms
                 <<" sprites="<<r.instances<<" save_bytes="<<r.bytes<<'\n';
    require(!jobs || plans,"missing allocation");
    if (plans) {
        require(plans->finished(),"allocation ran past settlement");
        if (jobs>=3) require(allocations.size()==pace.days,"missing daily competition");
        for (const auto& a:allocations) std::cout<<"assignment_mode="<<jobs<<" proposals_per_tick="<<budget
                 <<" input_lanes="<<pace.inputs
                 <<" block_avx2="<<(jobs>=7 && allocation::SeatBlock::wide())
                 <<" block_sse2="<<(jobs>=6 && !(jobs>=7 && allocation::SeatBlock::wide()) && allocation::SeatBlock::vectorized())
                 <<" setup_ms="<<a.setup<<" reserved_bytes="<<plans->storage_bytes()
                 <<" compute_ms="<<a.compute<<" worker_ms="<<a.worker
                 <<" permit_and_overhead_ms="<<a.worker-a.setup-a.compute-a.checked
                 <<" observed_ready_tick="<<a.observed<<" commit_tick="<<a.due<<" commit_ms="
                 <<a.commit<<" intermediate_audit_ms="<<a.audit
                 <<" worker_audit_ms="<<a.checked<<" release_ms="<<a.release
                 <<" slices="<<a.slices<<" proposed="<<a.outcome.proposals<<" evicted="<<a.outcome.displacements
                 <<" recycled="<<a.recycled<<'\n';
        Stopwatch final_check;
        allocation::audit(*plans,scattered);
        std::cout<<"final_allocation_audit_ms="<<final_check.ms()<<'\n';
        assignment.print("concurrent_allocation");
    }
    tick.print(plans?"paced_sim_and_allocation":"paced_sim_only");
    extract_ms.print("paced_publication");
    record.print("paced_record");
    wait_gpu.print("paced_submit_to_wait");
    sim.print("sim_plus_extract");
    if (!pace.uncapped) late.print("ms_since_planned_start");
    frame_times.print("paced_frame");
    opening.print("opening_slots");
    later.print("later_slots");
    std::cout<<"retained="<<retain<<" reused_frames="<<reused<<" first_reused="<<initial_reused
        <<" first_missed="<<60-opening.data.size()<<" first_upload="<<initial_uploads
        <<" first_issued="<<initial_issued<<" detail_bytes="<<view.city_layer.screen_bytes()<<'\n';
    rush_frames.print("paced_rush_frame");
    during_save.print("ticks_during_save");
    during_frames.print("frames_during_save");
    if (profile) {tasks.report();trace.report();}
    memory();
}
}

int main(int argc,char** argv) try {
    const bool registered=argc>1 && std::string_view(argv[argc-1])=="--runtime";
    if (registered) --argc;
    const bool uncapped=argc>1 && std::string_view(argv[argc-1])=="--uncapped";
    if (uncapped) --argc;
    const auto temporal=Temporal::parse(argc,argv);
    const bool serve=argc>1 && std::string_view(argv[argc-1])=="--serve-selection";
    if (serve) --argc;
    const unsigned n = argc>1 ? number(argv[1],100'000,30'000'000) : 400'000;
    const unsigned cities = argc>2 ? number(argv[2],1,8) : 4;
    // Modes 0/1 keep the original four-way offline comparison and optional
    // 80 Hz wall clock. 2 adds a configurable clock, 3 runs that clock
    // against the same headless trace without repeating the offline GPU runs.
    const auto mode=argc>3?number(argv[3],0,3):0u;
    const bool realtime=mode!=0;
    const auto regional=argc>4?number(argv[4],0,2):0u;
    const auto workshops=argc>8?number(argv[8],0,2):0u;
    const bool local=argc>9 && number(argv[9],0,1);
    const bool basins=argc>10 && number(argv[10],0,1);
    const auto width=argc>11?number(argv[11],1280,3840):1920;
    const bool expanded=argc>12 && number(argv[12],0,1);
    const bool profile=argc>13 && number(argv[13],0,1);
    // Keep historical CLI invocations as controls. The interactive viewer
    // uses retained detail by default.
    const bool retain=argc>14 && number(argv[14],0,1);
    const auto jobs=argc>7?number(argv[7],0,mode>=2?13:4):0u;
    Pace pace;
    pace.registered=registered;
    pace.temporal=temporal;
    pace.uncapped=uncapped;
    pace.serve_selection=serve;
    if (mode>=2) {
        pace.stress=true;
        pace.hz=argc>15?number(argv[15],20,10000):2000;
        pace.lanes=argc>16?number(argv[16],1,32):8;
        pace.town_lanes=argc>17?number(argv[17],0,pace.lanes-1):(local?pace.lanes/2:0);
        pace.methods.grain=argc>18?number(argv[18],1,65536):8;
        pace.methods.flags=argc>19?number(argv[19],0,Methods::supported):Methods::candidate;
        pace.days=argc>20?number(argv[20],1,30):1;
        pace.publish=argc>21?number(argv[21],1,pace.hz):std::min(pace.hz,60u);
        pace.inputs=argc>22?number(argv[22],1,16):1;
        pace.budget=argc>23?number(argv[23],1024,1'000'000):12'288;
        pace.wall_publish=argc>24 && number(argv[24],0,1);
        pace.audit_lanes=argc>25?number(argv[25],0,16):0;
        pace.recycle=argc>26 && number(argv[26],0,1);
        const auto placement=argc>27?number(argv[27],0,5):0u;
        if (placement) {
            require(jobs>=3,"placement experiment requires a daily allocation worker");
            require(placement<=2 || pace.registered,"pool placement needs registered runtime");
            pace.placement=bench::Placement::choose(placement);
        }
        pace.methods.validate();
        require(!pace.town_lanes || local,"split requires local traffic");
        require(!pace.audit_lanes || (jobs>=3 && pace.days>1),"worker audit needs multiple daily allocations");
        require(!pace.recycle || (jobs>=8 && pace.days>1),"reuse needs multiple packed allocations");
        require(!jobs || jobs>=3 || pace.days==1,"preloaded allocation requires a single day");
    }
    require(!serve || (jobs>=3 && temporal.enabled(Temporal::windows)),
            "responsive selection needs a scheduled worker and a windowed display");
    require(!uncapped || (pace.stress && pace.wall_publish && !profile),
            "uncapped measurement requires wall-time rendering without profiling");
    require(!temporal.enabled(Temporal::windows) ||
            (temporal.width>1 && registered && mode==3 && !profile && pace.wall_publish &&
            (!jobs || jobs>=3) && local && regional==2 && workshops && basins && expanded &&
            (pace.methods.flags&Methods::wheel)),"windowed display needs a complete registered stress fixture");
    require(argc<=(pace.stress?28:15) && (!profile || realtime),
        "usage: observe rows cities mode regions save_rate compact jobs workshops local basins width "
        "expanded profile retain [target_hz lanes town_lanes grain flags days publish_hz input_lanes budget wall_publish audit_lanes recycle placement] [--serve-selection] [--temporal mask width] [--uncapped] [--runtime]");
    const Viewport size{width,width*9/16};
    const auto art = fs::absolute(argv[0]).parent_path()/"coast.atlas";
    Reference ref;
    std::cout << "observe rows=" << n << " cities=" << cities << " seed=" << Population::seed
              << " regions=" << regional << " workshops="<<workshops<<" local="<<local<<" basins="<<basins;
    if (expanded) std::cout<<" capital=1";
    std::cout<<" ticks="<<pace.ticks()<<" viewport="<<size.width<<'x'<<size.height
             <<" warmup_frames=0 paced_initial_frames="<<realtime;
    if (pace.stress) {
        std::cout<<" stress="<<mode<<" days="<<pace.days<<" town_lanes="<<pace.town_lanes
                 <<" wall_publish="<<pace.wall_publish<<" audit_lanes="<<pace.audit_lanes
                 <<" recycle="<<pace.recycle<<" daily_timing=1";
        if (pace.placement.owner) std::cout<<" placement="<<pace.placement.layout
            <<" owner_mask="<<pace.placement.owner
            <<" allocation_mask="<<pace.placement.allocation<<" drawing_mask="<<pace.placement.drawing;
        if (pace.placement.workers) std::cout<<" pool_mask="<<pace.placement.workers
            <<" writer_mask="<<pace.placement.writer<<" reserved_mask="<<pace.placement.reserved;
        pace.methods.print();
    }
    std::cout<<std::endl;
    pace.temporal.print();
    Stopwatch reference;
    for (unsigned scene=0;scene<(mode==3?1u:4u);++scene)
        run(ref,art,n,cities,scene,regional,workshops,local,basins,size,expanded,retain,pace);
    std::cout<<"offline_ms="<<reference.ms()<<'\n';
    if (realtime) {
        auto timed=jobs>=5?paced<allocation::Compact>:paced<Matching>;
        timed(ref,art,n,cities,regional,argc>5?number(argv[5],0,8192):0,
            argc>6 && number(argv[6],0,1),jobs,workshops,local,basins,size,expanded,profile,retain,pace);
    }
    std::cout << "reference_bytes tick_110=" << fs::file_size(ref.middle)
              << " tick_"<<pace.ticks()<<"=" << fs::file_size(ref.end) << " result=PASS\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
