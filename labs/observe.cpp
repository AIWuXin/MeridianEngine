#include "scene.hpp"
#include "quality.hpp"
#include "shift_panel.hpp"
#include "street_panel.hpp"
#include "comparison.hpp"
#include "allocation.hpp"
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

void run(Reference& ref,const fs::path& art,unsigned n,unsigned cities,unsigned mode,U32 regional,U32 workshops,bool local,bool basins,Viewport size,bool expanded,bool retain) {
    static const std::array names{"headless","fixed","flight","restore+flight"};
    const U32 lanes = mode==0 ? 1u : 4u;
    Executor pool(lanes);
    auto world = std::make_unique<Scenario>();
    world->initialize(n,cities,1,pool,true,regional,workshops,local,basins,expanded);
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
    for (unsigned t=0;t<Population::period;++t) {
        Stopwatch timer;
        world->step(pool);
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
    auto key = world->audit(1);
    if (!mode) save(*world,ref.end);
    else compare(*world,ref.end);
    std::cout << " checked_ticks=6000 digest=" << key << '\n';
    if (world->districts) { world->districts->report(); std::cout<<'\n'; }
    if (world->workshops) world->workshops->report();
    if (world->settlements) world->settlements->report();
    steps.print("sim");
    visible.print("extract");
    frames.print("offscreen_frame");
    memory();
    std::cout << std::flush;
}

void paced(Reference& ref,const fs::path& art,unsigned n,unsigned cities,U32 regional,U32 rate,bool compact,U32 jobs,U32 workshops,bool local,bool basins,Viewport size,bool expanded,bool profile,bool retain) {
    Stopwatch loading;
    ThreadTrace tasks(profile?6000u:0u);
    FrameTrace trace;
    Executor pool(4);
    Scenario world;
    world.initialize(n,cities,1,pool,true,regional,workshops,local,basins,expanded);
    auto poses=expanded?std::make_unique<city::StreetCapture>(*world.capital):nullptr;
    const auto witness=expanded?capital_trip:sample_trip;
    const auto location=visit(world);
    Panels panel;
    d3d11::Config cfg{size,Scene::slots};
    d3d11::Renderer gpu(cfg);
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
    // Modes 3/4 include input preparation on the scheduled worker.
    // Scratch is a deterministic function of the fixture and proposal
    // count, not part of the current day's authoritative archive.
    std::unique_ptr<Matching> plans;
    constexpr U32 budget=12'288;
    Samples assignment;
    assignment.data.reserve(6000);
    const bool scattered=jobs==2 || jobs==4;
    double scheduled_setup=0,scheduled_commit=0;
    U32 observed_ready=0;
    if (jobs) require(n%4000==0,"allocation requires groups of 4000");
    if (jobs && jobs<3) {
        Stopwatch start;
        plans=std::make_unique<Matching>(allocation::fixture(n,scattered,pool));
        std::cout<<"assignment_mode="<<jobs<<" proposals_per_tick="<<budget
                 <<" setup_ms="<<start.ms()<<" reserved_bytes="<<plans->storage_bytes()<<std::endl;
    }
    Publication<TrafficFrame> ring;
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
    std::exception_ptr error;
    Samples sim,frame_times,late,rush_frames,during_save,during_frames;
    sim.data.reserve(6000); late.data.reserve(6000); frame_times.data.reserve(4500);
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
    slow_steps.reserve(6000); slow_frames.reserve(4500);
    tick.data.reserve(6000); extract_ms.data.reserve(6000);
    record.data.reserve(4500); wait_gpu.data.reserve(4500);
    double captured_ms=0,issued_ms=0,completed_ms=0,join_ms=0;
    std::uint64_t completed_at=0;
    DeadlineWait waiter;
    const auto t0 = Clock::now();
    std::jthread producer([&](std::stop_token stop) {
        try {
            DeadlineWait sim_waiter;
            AsyncSaver saver;
            std::unique_ptr<ScheduledTask<Matching>> scheduled;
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
            for (unsigned i=0; i<6000 && !stop.stop_requested(); ++i) {
                auto target = t0 + std::chrono::microseconds(i*12500ULL);
                sim_waiter.until(target);
                if (profile) tasks.begin();
                Stopwatch elapsed;
                if (!i && jobs>=3) {
                    scheduled=std::make_unique<ScheduledTask<Matching>>(0,6000,
                        [&,n,scattered](WorkPermit& credit) {
                            Stopwatch start;
                            Executor generation(1);
                            Matching plan(allocation::fixture(n,scattered,generation));
                            scheduled_setup=start.ms();
                            while (!plan.finished() && credit.acquire()) {
                                Stopwatch slice;
                                plan.advance(budget);
                                assignment.add(slice.ms());
                            }
                            return plan;
                        });
                }
                world.step(pool);
                if (scheduled) {
                    if (!observed_ready && scheduled->ready()) observed_ready=i+1;
                    Stopwatch commit;
                    if (auto result=scheduled->advance(i+1)) {
                        require(i==5999,"early plan publication");
                        plans=std::make_unique<Matching>(std::move(*result));
                        scheduled_commit=commit.ms();
                    }
                } else if (plans && !plans->finished()) {
                    Stopwatch slice;
                    plans->advance(budget);
                    assignment.add(slice.ms());
                }
                const auto after_tick=elapsed.ms();
                static_cast<void>(ring.publish([&](TrafficFrame& out){
                    extract(world,out,witness,no_link,true,location,poses.get());
                }));
                const auto out_ms=elapsed.ms()-after_tick;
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
                        [version](ArchiveWriter& out){version->save(out);},std::move(tuning)),
                        "cannot submit capture");
                    issued_ms=capture.ms();
                    writing.store(true);
                } else if (saver.pending()) {
                    during_save.add(elapsed.ms());
                    if (saver.ready()) finish();
                }
                sim.add(elapsed.ms());
                tick.add(after_tick); extract_ms.add(out_ms);
                slow_steps.push_back({i,bytes.load(),after_tick,out_ms,sim.data.back()});
                late.add(std::chrono::duration<double,std::milli>(Clock::now()-target).count());
                if (profile) tasks.add(i,after_tick,after_tick+out_ms,late.data.back());
                ref.record(world,false);
            }
            if (saver.pending()) finish();
        } catch (...) { error = std::current_exception(); }
        done.store(true);
    });
    U64 presented = 0, missed = 0, key = 0, fallback=0, budget_limited=0, missing_snapshot=0;
    U64 missed_saving=0,census_frames=0,with_links=0,empty_census=0;
    U32 peak_bins=0,peak_sprites=0;
    U64 peak_agents=0;
    U32 work_frames=0,street_frames=0;
    GroundQuality quality;
    while (!done.load()) {
        const auto elapsed = std::chrono::duration<double>(Clock::now()-t0).count();
        auto read = ring.latest();
        if (read) {
            Stopwatch watch;
            const bool saving=writing.load();
            // Start at the busy crossing. The first timed descent now
            // overlaps the actual burst, closure and background copy.
            const auto cpu=frame(view,*read,std::fmod(.25+elapsed/25.,1.),true,elapsed,.4/25.,
                panel,profile?&trace:nullptr);
            const auto all=watch.ms();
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
    auto seconds = std::chrono::duration<double>(Clock::now()-t0).count();
    std::cout << "mode=paced compact="<<compact<<" buffered="<<(rate!=0)<<" save_mib_s="<<(rate>1?rate:0)<<" lanes=4 target_ticks_hz=80 target_frames_hz=60 elapsed_s=" << seconds
              << " high_resolution=" << waiter.high_resolution() << " last_read_sequence=" << key << " skipped_publications=" << ring.skipped()
              << " missed_frame_slots=" << missed << " frame_slots="<<presented<<" digest=" << world.audit(1);
    compare(world,ref.end);
    std::cout << '\n';
    require(!missing_snapshot && frame_times.data.size()+missed==presented,"empty frame or lost slot");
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
    const auto canonical=compare_file(ref.saved,ref.middle,compact);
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
    std::cout << "over_sim_budget=" << std::count_if(sim.data.begin(),sim.data.end(),
        [](double t) {return t>12.5;})
        <<" late_sim_completions="<<std::count_if(late.data.begin(),late.data.end(),
        [](double t) {return t>12.5;}) << '\n';
    if (rate) require(bytes.load()==fs::file_size(ref.saved),"missing write progress");
    auto longer=[](const auto& a,const auto& b){return a.all_ms>b.all_ms;};
    std::sort(slow_steps.begin(),slow_steps.end(),longer);
    std::sort(slow_frames.begin(),slow_frames.end(),longer);
    if (slow_steps.size()>6) slow_steps.resize(6);
    if (slow_frames.size()>6) slow_frames.resize(6);
    for (auto& s:slow_steps)
        std::cout<<"step_index="<<s.tick<<" total_ms="<<s.all_ms<<" simulation_ms="<<s.tick_ms
                 <<" publish_ms="<<s.extract_ms<<" save_bytes="<<s.bytes<<'\n';
    for (auto& r:slow_frames)
        std::cout<<"frame_slot="<<r.slot<<" snapshot="<<r.tick<<" total_ms="<<r.all_ms
                 <<" record_ms="<<r.record_ms<<" gpu_wait_ms="<<r.wait_ms
                 <<" sprites="<<r.instances<<" save_bytes="<<r.bytes<<'\n';
    require(!jobs || plans,"missing allocation");
    if (plans) {
        require(plans->finished(),"allocation ran past settlement");
        if (jobs>=3) std::cout<<"assignment_mode="<<jobs<<" proposals_per_tick="<<budget
            <<" setup_ms="<<scheduled_setup<<" reserved_bytes="<<plans->storage_bytes()
            <<" observed_ready_tick="<<observed_ready<<" commit_tick=6000 commit_ms="
            <<scheduled_commit<<'\n';
        allocation::audit(*plans,scattered);
        assignment.print("concurrent_allocation");
    }
    tick.print(plans?"paced_sim_and_allocation":"paced_sim_only");
    extract_ms.print("paced_publication");
    record.print("paced_record");
    wait_gpu.print("paced_submit_to_wait");
    sim.print("sim_plus_extract");
    late.print("ms_since_planned_start");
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
    const unsigned n = argc>1 ? number(argv[1],100'000,30'000'000) : 400'000;
    const unsigned cities = argc>2 ? number(argv[2],1,8) : 4;
    const bool realtime = argc>3 && number(argv[3],0,1);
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
    require(argc<=15 && (!profile || realtime),"unexpected observe argument");
    const Viewport size{width,width*9/16};
    const auto art = fs::absolute(argv[0]).parent_path()/"coast.atlas";
    Reference ref;
    std::cout << "observe rows=" << n << " cities=" << cities << " seed=" << Population::seed
              << " regions=" << regional << " workshops="<<workshops<<" local="<<local<<" basins="<<basins;
    if (expanded) std::cout<<" capital=1";
    std::cout<<" ticks=6000 viewport="<<size.width<<'x'<<size.height
             <<" warmup_frames=0 paced_initial_frames="<<realtime<<'\n';
    for (unsigned mode=0;mode<4;++mode) run(ref,art,n,cities,mode,regional,workshops,local,basins,size,expanded,retain);
    if (realtime) paced(ref,art,n,cities,regional,argc>5?number(argv[5],0,8192):0,
        argc>6 && number(argv[6],0,1),argc>7?number(argv[7],0,4):0u,workshops,local,basins,size,expanded,profile,retain);
    std::cout << "reference_bytes tick_110=" << fs::file_size(ref.middle)
              << " tick_6000=" << fs::file_size(ref.end) << " result=PASS\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
