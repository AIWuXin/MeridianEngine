#include "edit_check.hpp"
#include "film_city.hpp"
#include "inspector.hpp"
#include "shift_panel.hpp"
#include "visit_panel.hpp"
#include <cstdio>
#include <filesystem>
#include <fcntl.h>
#include <io.h>
#include <thread>

// An offline camera path for inspecting real geometry, planning, traffic and
// art transitions. Frames are raw RGBA on stdout, diagnostics on stderr.
// Offline tile convergence is deliberately excluded from realtime benchmarks.
namespace {
using namespace lab;
using U32=std::uint32_t;
constexpr U32 fps=60, duration=278, frames=fps*duration;
constexpr Viewport output{1280,720};

struct Take {
    Scene& scene;
    TrafficRun traffic{true,30'000'000,false,0,true};
    TrafficRun ferry{true,0,false,2};
    TrafficFrame snapshot;
    const U32 site;
    const Frame village;
    const Frame bridge;
    const Frame dock;
    Frame plot;
    const double close;
    const double orbit;
    U32 max_passes{},peak_instances{},peak_active{},peak_links{},peak_markers{};
    bool planned{},placed{},closed{},visited{},reopened{};
    bool predicted{},completed{},queued{},boarded{};
    U32 badge_frames{},boat_frames{};
    U32 preview_frames{},link_frames{},marked_frames{};
    U32 ticket{},traced{},low_frames{},high_frames{},both_routes{};
    explicit Take(Scene& view):
        scene(view),site(view.remote_begin+(view.primary_sites-view.remote_begin)/2),
        village(view.ports[site].anchor),
        bridge(terrain::crossing_frame.surface(terrain::crossing_offset(31.5,24.),terrain::radius),
               terrain::crossing_frame.up()),
        dock(terrain::crossing_frame.surface(terrain::crossing_offset(31.5,40.),terrain::radius),
             terrain::crossing_frame.up()),
        close(IsoGrid{}.zoom_for(view.camera)),orbit(view.camera.lens().max_zoom) {
        traffic.step();
        traffic.publish(snapshot,sample_trip);
        std::cerr<<"site="<<site<<" fps="<<fps<<" size="<<output.width<<"x"<<output.height
                 <<" near_zoom="<<close<<" planet_zoom="<<orbit<<"\n";
    }
    void camera(double t,double within) {
        auto& cam=scene.camera;
        auto move=[&](Frame a,double za,Frame b,double zb,double begin,double end) {
            cam.focus(a);
            cam.set_zoom(za);
            Flight(cam,b,zb).sample(cam,(t-begin)/(end-begin));
        };
        if (t<12) move(scene.shore,close,scene.shore,orbit,2.5,11.5);
        else if (t<15) move(scene.shore,orbit,village,orbit,12,15);
        else if (t<23) move(village,orbit,village,1.15,15,23);
        else if (t<31) {
            if (!planned) {
                cam.focus(village);
                cam.set_zoom(1.15);
                scene.editor.active=true;
                scene.editor.site=site;
                scene.editor.style=1;
                scene.cache.begin(1);
                auto p=edit_check::vacant(scene);
                auto ground=cam.pick(p);
                require(ground.has_value(),"cannot anchor vacant lot");
                plot=Frame(*ground,village.up());
                scene.editor.active=false;
                planned=true;
            }
            if (t<29) move(village,1.15,plot,close,23.35,25.25);
            else move(plot,close,village,1.15,29,31);
            if (t>=25.25 && !placed) {
                scene.editor.active=true;
                scene.editor.cursor=cam.center();
                if (t>=27.) {
                    require(scene.edit_at(scene.editor.cursor,false,false),"placement failed");
                    scene.editor.active=false;
                    placed=true;
                }
            }
            if (t>=28.7) scene.selected=0;
        } else if (t<39) move(village,1.15,village,orbit,31,39);
        else if (t<52.) {
            const auto& data=snapshot.regions;
            if (!ticket) {
                double best=-1.;
                for (const auto& f:data.journeys) {
                    auto here=scene.map.position(data,f,within);
                    auto remaining=length(here-scene.map.center(f.to));
                    if (remaining<1. || f.history.size()<3) continue;
                    auto length_so_far=length(here-scene.map.center(f.from));
                    bool sea=false;
                    for (auto k=f.history.begin;k<f.history.end;++k)
                        for (auto p:data.geography->graph->trace(data.traversed[k]/2))
                            sea|=data.geography->water[p.cell]!=0;
                    auto score=length_so_far+.2*remaining+.12*sea;
                    if (score>best) {best=score;ticket=static_cast<U32>(f.id);}
                }
                std::cerr<<"follow_ticket="<<ticket<<'\n';
            }
            const auto* f=scene.map.find(data,ticket);
            require(f,"lost convoy while filming");
            auto focus=Frame(scene.map.position(data,*f,within));
            scene.selected=Scene::convoy_id+ticket;
            if (t<42.) move(village,orbit,focus,orbit,39,42);
            else if (t<49.) move(focus,orbit,focus,14.9,42.,45.);
            else move(focus,14.9,focus,orbit,49.,52.);
        } else if (t<72.5) {
            scene.selected=0;
            if (!scene.chart.report) scene.chart.open(true);
            scene.chart.enabled=t<69.;
            scene.chart.stage=t<61.?0u:2u;
            if (t>=58.) {
                if (!scene.chart.delivery) {
                    scene.chart.stage=0;
                    require(scene.chart.dispatch(true),"failed to start water trial");
                }
                auto& simulation=*scene.chart.delivery;
                const double position=t<61.?(t-58.)*4.:
                    t<63.?12.+(t-61.)*10.:32.+(t-63.)*40.;
                if (position>=12. && simulation.sim.traffic().now()<12)
                    simulation.advance(0,11.999);
                scene.chart.stage=t<61.?0u:2u;
                simulation.advance(scene.chart.stage,position);
            }
            const auto focus=scene.chart.report->frame;
            const auto near_survey=scene.chart.zoom(cam);
            const auto* f=scene.map.find(snapshot.regions,ticket);
            require(f,"missing reference for flight");
            const auto start=Frame(scene.map.position(snapshot.regions,*f,within));
            if (t<55.) move(start,orbit,focus,orbit,52.,55.);
            else if (t<65.) move(focus,orbit,focus,near_survey,55.,58.);
            else if (t<69.) move(focus,near_survey,focus,orbit,65.,69.);
            else move(focus,orbit,bridge,orbit,69.,72.5);
        } else if (t<86.5) move(bridge,orbit,bridge,close,72.5,81.5);
        else if (t<90.) move(bridge,close,terrain::crossing_frame,4.1,86.5,89.65);
        else if (t<106.) {
            const Frame worker(scene.tracked(snapshot,within),terrain::crossing_frame.up());
            scene.selected=Scene::trip_id+sample_trip;
            move(terrain::crossing_frame,4.1,worker,.55,90.,92.75);
        } else {
            scene.selected=t>=112.5 && t<119.?Scene::trip_id+ferry_trip:0;
            move(dock,.12,dock,orbit,119.75,128.75);
        }
    }
    ProofPanel proof;
    daily::ShiftPanel shifts;
    U32 proof_frames{},shift_streets{},shift_globes{};
    bool change_seen{},home{};
    static constexpr U32 district=23796,resident=23'877'979-1;
    void settle(double t,double within) {
        for (U32 pass=1;;++pass) {
            require(pass<=128,"terrain did not converge");
            scene.render(t,128,128,&snapshot,within);
            const auto pages=scene.stream.stats();
            require(!pages.budget_limited,"capture exceeded tile budget");
            if (!pages.fallbacks && !scene.stream.backlog()) {
                max_passes=std::max(max_passes,pass);
                return;
            }
        }
    }
    void village_sequence(double t) {
        // Restart with the Z profile only after releasing the old world.
        // This keeps the peak close to that of one live session.
        if (!traffic.world->settlements) {
            traffic.world.reset();
            traffic=TrafficRun(true,30'000'000,false,0,true,true);
            scene.map.enabled=true;
            scene.map.show_routes=false;
        }
        const auto seconds=t-140.;
        const double moment=seconds<11.?89.+seconds*2.:
            seconds<15.?111.+(seconds-11.)*3.:seconds<17.?123.+(seconds-15.)*.5:
            seconds<19.?124.:124.+(seconds-19.)*6.;
        const auto goal=static_cast<Tick>(moment);
        if (traffic.world->calendar.now()<=goal) {
            while (traffic.world->calendar.now()<=goal) traffic.step();
            traffic.publish(snapshot,sample_trip,district);
        }
        auto& cam=scene.camera;
        const auto& data=snapshot.local;
        require(data.tick==goal+1 && data.focus.district==district &&
                data.agents==11'840'000 && snapshot.regions.population==30'000'000,
                "invalid shifts profile");
        const Frame target(scene.map.center(district));
        if (seconds<4.) {
            cam.focus(dock);
            cam.set_zoom(orbit);
            Flight(cam,target,17.7).sample(cam,seconds/4.);
        } else {
            cam.focus(target);
            const auto outward=seconds>=19.;
            cam.set_zoom(outward?.47:17.7);
            Flight(cam,target,outward?17.7:.47).sample(cam,outward?(seconds-19.)/7.5:(seconds-5.)/6.);
        }
        const bool closeup=cam.zoom()<5.2;
        const bool chosen=seconds>=14. && seconds<19.;
        scene.selected=chosen?Scene::resident_id+resident:closeup?0:Scene::district_id+district;
        settle(t,moment-goal);
        shifts.render(scene.gpu,output,data,closeup,chosen?resident:UINT32_MAX);
        shift_globes+=scene.local_markers!=0;
        shift_streets+=closeup && scene.represented!=0;
        if (chosen) {
            require(scene.pointer && resident>=data.focus.agents.begin &&
                resident<data.focus.agents.end,"selected resident disappeared");
            const auto id=resident-data.focus.agents.begin;
            if (data.tick==124) {
                const auto* trip=data.find(id);
                require(trip && trip->waited==6 && data.trips.size()==248 &&
                    scene.represented==248,"expected street delay missing");
                change_seen=true;
            }
            if (data.tick==125) {
                const auto m=daily::Memory::from(data.people[id]);
                require(m.arrival==125 && m.wait==6 && !data.find(id),"missing street arrival");
                home=true;
            }
        }
    }
    void main_sequence(double real) {
        // Pause the inspection shot while comparing the two complete
        // replays, then cut to the separate scheduled-service test.
        const bool inspect=real>=106. && real<116.;
        const double t=inspect?105.99:real>=116.?real-10.:real;
        // Keep the closure in shot. No skipped logical ticks, including
        // when rendering sparse review samples instead of the complete shot.
        const auto fine_time=t<39.?t*1.1:t<52.?42.9+(t-39.)*(17.1/13.):
            t<72.5?60.:t<80.?60.+(t-72.5)*2.:t<82.5?75.+(t-80.)*10.:
            t<94.?100.+(t-82.5)*(40./11.5):t<96.?140.:t<98.5?140.+(t-96.)*40.:
            t<104.5?240.+(t-98.5)*80.:t<106.?720.:
            t<108.?210.:t<113.?210.+(t-108.)*31.2:t<120.?366.+(t-113.)*16./7.:
            382.+(t-120.)*10.;
        const auto goal=static_cast<Tick>(fine_time);
        // A clearly labelled cut at 106 s switches to the independent
        // scheduled-service lab. No census is attached to that traffic.
        const bool local=t>=106.;
        auto& run=local?ferry:traffic;
        if (run.city().transport.now()<=goal) {
            while (run.city().transport.now()<=goal) run.step();
            run.publish(snapshot,local?ferry_trip:sample_trip);
        }
        camera(t,fine_time-goal);
        scene.map.enabled=!local && t>=31 && (t<52 || t>=72.5);
        scene.map.show_routes=scene.map.enabled;
        if (t>=81.5 && !local) {
            if (!snapshot.closed) visited=true;
            if (snapshot.closed && visited) closed=true;
            if (closed && !snapshot.closed) reopened=true;
        }
        settle(real,fine_time-goal);
        if (inspect) {
            if (!proof.visible()) proof.open(sample_trip);
            if (!proof.ready()) {
                const auto until=Clock::now()+std::chrono::seconds(20);
                while (!proof.ready()) {
                    require(Clock::now()<until,"evidence replay timeout");
                    proof.render(scene.gpu,output);
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                settle(real,fine_time-goal);
            }
            if (real>=109.5) proof.choose(UINT32_MAX);
            proof.render(scene.gpu,output);
            if (real>=109.5) require(proof.worker()+1==17050,"wrong evidence witness");
            ++proof_frames;
        }
        if (scene.editor.active) {
            require(scene.editor.hover && scene.editor.result.accepted(),"bad placement preview");
            ++preview_frames;
        }
        if (!local) {
            require(scene.map.settled()+snapshot.regions.in_transit==traffic.rows &&
                    snapshot.team.slots==7'500'000,"bad census");
            if (t>=93.) {
                const auto& w=snapshot.team;
                require(scene.team_visible && w.time==goal+1,"missing team view");
                ++badge_frames;
                if (w.time==141 && w.arrived==3 && w.value==162 && w.forecast==844) predicted=true;
                if (w.finish==674 && w.value==2269 && w.due==800) completed=true;
            }
        } else {
            require(!snapshot.regions.population && !snapshot.team && snapshot.ferry.mode==2,
                "mixed global and local states");
            const auto& f=snapshot.track;
            if (goal==210 && f.queue && f.queue->ahead==4531 && f.queue->entry==368)
                queued=true;
            if (goal>=368 && goal<378) {
                require(scene.selected_group && scene.on_boats && f.crossed==4 && scene.pointer,
                    "selected rider missing on ferry");
                boarded=true;
                ++boat_frames;
            }
        }
        if (placed && t>=27.1 && t<28) {
            scene.editor.site=site;
            static_cast<void>(edit_check::hit(scene,scene.camera.center(),Village::added));
        }
        if (t>=43. && t<51.) {
            require(scene.convoy_marks==1 && scene.trail_dots>0,"no actual convoy trail");
            ++traced;
        }
        if (t>=58. && t<65.) {
            require(scene.drawn_route_points,"no physical survey path");
            if (scene.retired_marks && scene.trial_marks>scene.retired_marks) ++both_routes;
            if (t<61.) ++low_frames;
            else ++high_frames;
        }
    }
    visits::Panel service;
    bool tested_well{},verified_well{},restored_site{};
    Frame water;
    void water_sequence(double seconds) {
        auto& cam=scene.camera;
        if (!scene.trial && !restored_site) {
            scene.selected=0;
            scene.editor.site=site;
            scene.editor.active=scene.editor.hide_guide=true;
            cam.focus(village);
            cam.set_zoom(1.15);
            settle(23.,0.);
            require(scene.start_visits() && scene.trial->demand.size()==1312,
                "unexpected service cohort");
        }
        if (seconds>=4. && !tested_well) {
            auto choice=scene.add_well();
            require(choice.edit && choice.tested==12 && choice.result.elapsed==30484 &&
                choice.original.elapsed==34268,"incorrect service forecast");
            const auto part=scene.worksite()->geometry(scene.art,*choice.edit->after);
            water=Frame(part.anchor,village.up());
            tested_well=true;
        }
        if (seconds>=16.8 && !restored_site) {
            require(verified_well && scene.history(false) && !scene.cache.changed_sites(),
                "could not restore service layout");
            scene.trial.reset();
            scene.editor={};
            scene.selected=0;
            restored_site=true;
        }
        if (scene.trial) {
            auto& study=*scene.trial;
            const auto time=seconds<4.?std::min(34.,seconds*10.):
                seconds<10.?std::min(34.,(seconds-4.)*10.):
                std::min(162.,34.+(seconds-10.)*32.);
            const auto tick=static_cast<U64>(time);
            while (study.now()<tick) study.step();
            study.fraction=time-static_cast<double>(tick);
            if (study.now()==34) require(study.original.completed==590 &&
                study.plan.completed==(tested_well?635u:590u),"cohort drift");
            if (study.now()==162) {
                require(!study.running() && study.original.waiting==26636 &&
                    study.plan.waiting==23220 && study.original.walking==7632 &&
                    study.plan.walking==7264,"unexpected final visit balance");
                verified_well=true;
            }
        }
        auto move=[&](Frame a,double za,Frame b,double zb,double begin,double end) {
            cam.focus(a);
            cam.set_zoom(za);
            Flight(cam,b,zb).sample(cam,(seconds-begin)/(end-begin));
        };
        if (seconds<7.5) move(village,1.15,village,.86,0.,1.2);
        else if (seconds<10.75) move(village,.86,water,close,7.5,9.5);
        else if (seconds<16.8) move(water,close,village,.86,10.75,13.7);
        else move(village,.86,village,1.15,16.8,18.);
        settle(23.+seconds,0.);
        if (scene.trial) service.render(scene.gpu,output,*scene.trial);
    }
    std::unique_ptr<city::CityFilm> final_city;
    void frame(U32 index,bool emit) {
        const auto t=static_cast<double>(index)/fps;
        if (t<23.) main_sequence(t);
        else if (t<41.) water_sequence(t-23.);
        else if (t<158.) main_sequence(t-18.);
        else if (t<186.) village_sequence(t-18.);
        else {
            if (!final_city) {
                traffic.world.reset();
                final_city=std::make_unique<city::CityFilm>(scene,Frame(scene.map.center(district)));
            }
            final_city->frame(t);
        }
        peak_instances=std::max(peak_instances,scene.gpu.stats().instances);
        peak_active=std::max(peak_active,static_cast<U32>(snapshot.agents.size()));
        peak_links=std::max(peak_links,scene.map.connections);
        peak_markers=std::max(peak_markers,scene.map.drawn);
        marked_frames+=scene.map.drawn>0;
        link_frames+=scene.map.connections>0;
        auto rgba=scene.gpu.readback();
        require(rgba.size()==output.width*output.height,"bad capture size");
        if (emit)
            require(std::fwrite(rgba.data(),4,rgba.size(),stdout)==rgba.size(),"broken output pipe");
        if (index%(fps*5)==0 || index==frames-1 || index==6030)
            std::cerr<<"frame="<<index<<" seconds="<<t<<" zoom="<<scene.camera.zoom()
                     <<" tick="<<(final_city?final_city->boundary():snapshot.tick)
                     <<" active="<<(final_city?final_city->active():snapshot.agents.size())
                     <<" shut="<<(final_city?final_city->closed():snapshot.closed)<<" bins="<<scene.map.drawn
                     <<" transfers="<<scene.map.connections<<" instances="<<scene.gpu.stats().instances<<"\n";
    }
    void verify() const {
        require(bool(final_city),"no city film");
        final_city->verify();
        require(tested_well && verified_well && restored_site,"missing visit comparison");
        std::cerr<<"cohort=1312 visits_at_34=635 base_at_34=590 wait_saved=3416 walk_saved=368\n";
        require(placed && closed && !reopened && scene.cache.changed_sites()==1 &&
                preview_frames && link_frames && traced && low_frames && high_frames && peak_active>10000,"missing film checkpoint");
        require(scene.chart.delivery && scene.chart.delivery->sim.complete() &&
                scene.chart.delivery->sim.conserved() && both_routes,"missing live tide trial");
        require(predicted && completed && queued && boarded,"missing team or ferry checkpoint");
        require(shift_globes && shift_streets && home && change_seen && proof_frames,
                "missing inspection or local trip");
        std::cerr<<"proof_frames="<<proof_frames<<" shift_globes="<<shift_globes
                 <<" shift_streets="<<shift_streets<<" resident="<<resident+1
                 <<" wait=6 arrival=125\n";
        std::cerr<<"badge_frames="<<badge_frames<<" forecast_at_141=844 actual=674"
                 <<" boat_frames="<<boat_frames<<" queue_at_210=4531 boarded=368\n";
        std::cerr<<"trial_delivered="<<scene.chart.delivery->sim.delivered
                 <<" simultaneous_routes_frames="<<both_routes
                 <<" trial_digest="<<scene.chart.delivery->sim.digest<<'\n';
        std::cerr<<"convergence_passes_max="<<max_passes<<" preview_frames="<<preview_frames
                 <<" peak_visible_instances="<<peak_instances<<" peak_active_journeys="<<peak_active
                 <<" census_frames="<<marked_frames<<" peak_bins="<<peak_markers
                 <<" with_transfers="<<link_frames<<" peak_transfers="<<peak_links
                 <<" convoy_frames="<<traced<<" survey_low="<<low_frames<<" survey_high="<<high_frames
                 <<" changes="<<scene.cache.changed_sites()<<" result=PASS\n";
    }
};
} // namespace

int main(int argc,char** argv) try {
    using namespace lab;
    bool review=argc==2 && std::string_view(argv[1])=="--check";
    require(review || argc==1,"usage: meridian_film [--check]");
    if (!review) {
        require(!_isatty(_fileno(stdout)),"pipe raw video through labs/film.cjs");
        require(_setmode(_fileno(stdout),_O_BINARY)!=-1,"cannot set binary output");
    }
    d3d11::Renderer gpu({output,Scene::slots});
    std::cerr<<"adapter="<<gpu.adapter()<<"\n";
    Scene scene(gpu,output,std::filesystem::absolute(argv[0]).parent_path()/"coast.atlas",0);
    Take film(scene);
    for (U32 i=0;i<frames;i+=review?15:1) film.frame(i,!review);
    if (review) film.frame(frames-1,false);
    film.verify();
    require(!std::fflush(stdout),"capture flush failed");
} catch (const std::exception& e) {
    std::cerr<<"error: "<<e.what()<<"\n";
    return 1;
}
