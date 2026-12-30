#include "scene.hpp"
#include "quality.hpp"
#include "street_panel.hpp"
#include "street_tables.hpp"
#include <meridian/deadline.hpp>
#include <atomic>
#include <thread>

namespace {
using namespace lab;
using city::StreetDay;
using city::StreetTotals;
using city::Streets;
using city::StreetFrame;
using city::StreetPanel;
using city::StreetCapture;
using city::street_focus;
using city::grid;
struct Control {
    std::array<StreetTotals,2> stats;
    std::size_t queued,moving;
    std::array<std::size_t,4> bridge;
    explicit Control(const StreetDay& d):stats(d.stats) {
        queued=d.transit.counts().queued;
        moving=d.transit.counts().moving;
        for (U32 i=0;i<4;++i) bridge[i]=d.transit.queue_size(d.roads.bridge[i]);
    }
    bool operator==(const Control&) const=default;
};
struct Timing {
    Samples ticks,snapshots,all,completion,early,late;
    U64 missed{},over{},peak_queue{},peak_active{};
    void start(U32 n) {
        for (auto* sample:{&ticks,&snapshots,&all,&completion,&early,&late}) sample->data.reserve(n);
    }
    void step(const StreetDay& day,double tick_ms,double total_ms,double elapsed_ms) {
        const auto load=day.transit.counts();
        peak_queue=std::max<U64>(peak_queue,load.queued);
        peak_active=std::max<U64>(peak_active,load.total());
        ticks.add(tick_ms);
        snapshots.add(total_ms-tick_ms);
        all.add(total_ms);
        completion.add(elapsed_ms);
        (day.now()<=472?early:late).add(total_ms-tick_ms);
        missed+=elapsed_ms>12.5;
        over+=total_ms>12.5;
    }
    void report() const {
        ticks.print("logic");
        snapshots.print("publish");
        early.print("publish_early");
        late.print("publish_late");
        all.print("logic_and_publish");
        completion.print("since_due");
        std::cout<<"over_sim_budget="<<over<<" late_sim_completions="<<missed
            <<" peak_queue="<<peak_queue<<" peak_active="<<peak_active<<'\n';
    }
};
void pose(Camera& lens,double seconds) {
    const auto cycle=std::fmod(seconds/12.,1.);
    const auto valley=terrain::ramp(.0,.35,cycle)-terrain::ramp(.63,1.,cycle);
    auto focus=Point{0,-62}*(1.-valley)+Point{0,2}*valley;
    lens.focus(street_focus(focus));
    lens.set_zoom(grid.zoom_for(lens,64.)+valley*std::log2(64./1.15));
}
void run(const std::filesystem::path& atlas,U32 width,U32 steps,bool profile,bool table) {
    using namespace std::chrono;
    const Viewport size{width,width*9/16};
    d3d11::Renderer gpu({size,Scene::slots});
    Scene scene(gpu,size,atlas,3);
    Streets roads(scene.city_site.view,Streets::Width::narrow);
    std::cout<<std::fixed<<std::setprecision(6)<<"street_live w="<<width<<" h="<<size.height
        <<" ticks="<<steps<<" people=100000 target_ticks_hz=80 target_frames_hz=60 adapter="<<gpu.adapter()<<std::endl;
    std::vector<Control> control;
    control.reserve(steps);
    std::string expected;
    {
        StreetDay reference(roads);
        Samples cost;
        cost.data.reserve(steps);
        for (U32 i=0;i<steps;++i) {
            Stopwatch timer;
            reference.step();
            cost.add(timer.ms());
            control.emplace_back(reference);
        }
        expected=reference.save();
        cost.print("headless");
    }
    StreetDay experiment(roads);
    if (table) {
        Executor workers(4);
        city::StreetTables directions(roads,workers,false);
        directions.apply(experiment.transit);
        directions.report();
    }
    std::cout<<"layout="<<scene.city_site.places.digest<<" streets_digest="<<roads.digest
        <<" roster="<<experiment.roster<<'\n';
    StreetCapture camera(experiment);
    StreetPanel board;
    Publication<StreetFrame> ring;
    Timing work;
    work.start(steps);
    ThreadTrace tasks(profile?steps:0u);
    FrameTrace trace;
    auto publish=[&] {
        require(ring.publish([&](StreetFrame& f){camera.copy(experiment,f,161);}),"pinned observation");
    };
    constexpr U32 witness=161;
    scene.selected=Scene::street_id+witness;
    scene.marker=false;
    pose(scene.camera,0);
    require(scene.prime_terrain(),"cannot prepare street view");
    const auto allowance=streaming::allowance(size);
    publish();
    {
        auto baseline=ring.latest();
        scene.render(0,allowance.issue,allowance.upload,nullptr,0,{},&*baseline);
        board.render(gpu,size,&*baseline,witness,8);
        gpu.wait();
    }
    Samples cpu,frames,draw,detail,blend,atlas_only;
    GroundQuality quality;
    for (auto* seq:{&cpu,&frames,&draw,&detail,&blend,&atlas_only}) seq->data.reserve(steps);
    std::exception_ptr error;
    std::atomic<bool> done=false;
    DeadlineWait pacing;
    const auto start=Clock::now()+milliseconds(20);
    std::jthread sim([&](std::stop_token stop) {
        try {
            DeadlineWait deadline;
            for (U32 i=0;i<steps && !stop.stop_requested();++i) {
                const auto due=start+microseconds(U64{i}*12500);
                deadline.until(due);
                if (profile) tasks.begin();
                Stopwatch timer;
                experiment.step();
                auto logic=timer.ms();
                publish();
                const auto total=timer.ms(),late=duration<double,std::milli>(Clock::now()-due).count();
                if (profile) tasks.add(i,logic,total,late);
                work.step(experiment,logic,total,late);
                require(control[i]==Control(experiment),"camera changed street results");
            }
        } catch (...) {error=std::current_exception();}
        done.store(true);
    });
    U64 slot=0,missed=0,too_slow=0,peak_icons=0,peak_people=0,peak_quads=0;
    U32 last_tick=0,diversion=0,seen=0,slow_tick=0;
    double worst=0;
    pacing.until(start);
    while (!done.load()) {
        Stopwatch timer;
        const auto elapsed=duration<double>(timer.start-start).count();
        auto frame=ring.latest();
        require(frame && frame->tick>=last_tick && frame->watch==witness,"broken street publication");
        last_tick=frame->tick;
        const auto phase=duration<double>(timer.start-frame->published).count()*80;
        pose(scene.camera,elapsed);
        std::array<Camera,2> future{scene.camera,scene.camera};
        pose(future[0],elapsed+.2);
        pose(future[1],elapsed+.4);
        if (profile) trace.begin(gpu);
        scene.render(elapsed,allowance.issue,allowance.upload,nullptr,phase,future,&*frame,profile?&trace:nullptr);
        board.render(gpu,size,&*frame,witness,8);
        if (profile) trace.submit(gpu,scene.city_layer.stats.detail);
        const auto submitted=timer.ms();
        gpu.wait();
        const auto total=timer.ms();
        if (profile) trace.collect(gpu);
        cpu.add(submitted);
        draw.add(total-submitted);
        frames.add(total);
        const auto factor=scene.city_layer.stats.detail;
        (factor==1.f?detail:factor>0?blend:atlas_only).add(total);
        if (total>worst) {worst=total;slow_tick=last_tick;}
        peak_quads=std::max<U64>(peak_quads,gpu.stats().instances);
        peak_people=std::max<U64>(peak_people,scene.represented);
        peak_icons=std::max<U64>(peak_icons,scene.figures);
        too_slow+=total>1000./60;
        diversion+=frame->closed && frame->lines[2]+frame->lines[3]>0;
        seen+=scene.selected_group!=0;
        require(scene.streets.accounted==scene.represented && scene.figures<=scene.represented &&
            scene.represented<=frame->active.size() && frame->arrived+frame->active.size()==frame->sent &&
            !gpu.stats().cached_pixels,"invalid street frame");
        quality.sample(scene.camera,scene.stream,elapsed);
        auto next=[&] {return start+microseconds(slot*1'000'000/60);};
        ++slot;
        while (Clock::now()>next()) {++missed;++slot;}
        pacing.until(next());
    }
    sim.join();
    if (error) std::rethrow_exception(error);
    const auto seconds=duration<double>(Clock::now()-start).count();
    require(experiment.now()==steps && ring.latest()->tick==steps && !ring.skipped() &&
        expected==experiment.save() && !frames.data.empty() && peak_icons &&
        (steps<700 || (seen && diversion)),"incomplete street trace");
    work.report();
    std::cout<<"table_queries="<<experiment.transit.network().stats().direction_queries<<'\n';
    if (profile) { tasks.report(); trace.report(); }
    cpu.print("view_cpu");
    draw.print("gpu_wait");
    frames.print("street_frame");
    detail.print("street_close");
    blend.print("street_blend");
    atlas_only.print("street_far");
    quality.report();
    std::cout<<"elapsed_s="<<seconds<<" over_60hz="<<too_slow<<" missed_frame_slots="<<missed
        <<" peak_sprites="<<peak_quads<<" peak_people="<<peak_people<<" peak_icons="<<peak_icons
        <<" followed_frames="<<seen<<" diversion_frames="<<diversion<<" worst_tick="<<slow_tick
        <<" last_display_tick="<<last_tick<<" last_published_tick="<<ring.latest()->tick
        <<" skipped_publications="<<ring.skipped()<<" replay_ticks="<<control.size()<<" equal_archive=1"
        <<" digest="<<experiment.digest()<<'\n';
    memory();
    std::cout<<"result=PASS\n";
}
} // namespace
int main(int argc,char** argv) try {
    const auto width=argc>1?number(argv[1],960,7680):1920u;
    const auto steps=argc>2?number(argv[2],120,6000):960u;
    const bool profile=argc>3 && number(argv[3],0,1);
    const bool table=argc<=4 || number(argv[4],0,1);
    require(argc<=5,"usage: street_live [width [steps [trace [table]]]]");
    run(std::filesystem::absolute(argv[0]).parent_path()/"coast.atlas",width,steps,profile,table);
} catch (const std::exception& e) {
    std::cerr<<"street_live: "<<e.what()<<'\n';
    return 1;
}
