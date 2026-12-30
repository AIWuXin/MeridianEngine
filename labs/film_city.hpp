#pragma once
#include "scene.hpp"
#include "street_panel.hpp"

// Offline follow-up to the village shot. Each segment owns one live
// simulation. The camera samples its immutable published frame. Never
// interpolate a route from a later observation or a screenshot.
namespace lab::city {
class CityFilm {
    static constexpr double start=186.;
    Scene& scene;
    Camera& cam;
    Frame from;
    const Frame heart=street_focus({0,0}),north=street_focus({0,-62});
    const double city_zoom,street_zoom;
    StreetPanel panel;
    std::shared_ptr<const Capital> plan=Capital::reference();
    struct Crowd {
        StreetDay run;
        StreetCapture pose;
        StreetFrame view;
        explicit Crowd(const Streets& roads):run(roads),pose(run) {}
    };
    std::unique_ptr<Crowd> crowd;
    std::unique_ptr<TrafficRun> global;
    TrafficFrame image;
    U32 selected=UINT32_MAX;
    U32 queue_frames{},street_frames{},team_frames{},orbital_frames{},dusk_frames{};
    bool delayed{},early{},timely{},late{},complete{},returning{},bridge{},arrived{};
    U32 passes{};
    void fly(Frame a,double za,Frame b,double zb,double u) {
        cam.focus(a);
        cam.set_zoom(za);
        Flight(cam,b,zb).sample(cam,std::clamp(u,0.,1.));
    }
    void paint(double time,const StreetFrame& f,double phase,U32 watch,bool hud) {
        const auto* data=global?&image:nullptr;
        scene.selected=watch!=UINT32_MAX?Scene::street_id+watch:0;
        for (U32 pass=1;;++pass) {
            require(pass<=128,"city recording terrain did not converge");
            scene.render(time,128,128,data,phase,{},data?nullptr:&f);
            const auto pages=scene.stream.stats();
            require(!pages.budget_limited,"city capture exceeded tile budget");
            if (!pages.fallbacks && !scene.stream.backlog()) {
                passes=std::max(passes,pass);
                break;
            }
        }
        require(scene.figures<=scene.represented && scene.represented<=f.active.size(),
                "miscounted visible residents in film");
        if (hud) panel.render(scene.gpu,cam.viewport(),&f,watch,StreetPanel::recording);
        if (watch!=UINT32_MAX) {
            require(scene.pointer.has_value(),"lost selected resident");
            if (global) {
                require(scene.team_visible && f.team.id==capital_trip/4 && f.team.goal==2146,
                        "recorded wrong team");
                ++team_frames;
            }
        }
        if (scene.represented) ++street_frames;
    }
    void independent(double seconds) {
        auto& x=*crowd;
        const auto cursor=std::min(700.,1.+seconds*40.);
        auto boundary=static_cast<U32>(cursor);
        if (boundary!=x.view.tick) {
            while (x.run.now()<boundary) x.run.step();
            x.pose.copy(x.run,x.view);
        }
        auto& f=x.view;
        require(f.tick==boundary && f.residents()==100'000,"street clock drift");
        if (seconds<2.75) fly(from,17.7,heart,17.7,seconds/2.75);
        else if (seconds<11.) fly(heart,17.7,heart,city_zoom,(seconds-2.75)/7.75);
        else if (seconds<21.25) fly(heart,city_zoom,north,street_zoom,(seconds-11.)/5.75);
        else fly(north,street_zoom,heart,city_zoom,(seconds-21.25)/3.75);
        U32 watch=UINT32_MAX;
        if (seconds>=17.5 && seconds<21.25) {
            if (selected==UINT32_MAX) {
                const auto it=std::find_if(f.active.begin(),f.active.end(),[](const Stride& a) {
                    return a.queued() && a.y==-62 && std::abs(a.x)==2;
                });
                require(it!=f.active.end(),"no street queue to inspect");
                selected=it->id;
                x.pose.copy(x.run,f,selected);
            }
            watch=selected;
            auto p=f.find(watch);
            require(f.closed && f.tick==700 && p && p->queued() && f.lines[2]+f.lines[3],
                "lost bridge diversion");
            ++queue_frames;
        }
        paint(start+seconds,f,cursor-boundary,watch,seconds>=10.5 && seconds<21.25);
    }
    void world(bool closed) {
        if (global && global->closure==closed) return;
        // Free the previous roster before provisioning the next one.
        crowd.reset();
        global.reset();
        image=TrafficFrame{};
        global=std::make_unique<TrafficRun>(closed,30'000'000,false,0,true,true,true,true);
        panel.invalidate();
        scene.map.enabled=true;
        scene.map.show_routes=false;
    }
    // Hold integer publication boundaries at the same points as the
    // viewer and guide. The movement between them comes from Transit.
    static double morning(double s) {
        if (s<5.5) return 170.;
        if (s<13.5) return 170.+(s-5.5)*17.5;
        if (s<17.5) return 310.;
        if (s<20.5) return 310.+(s-17.5)*7.;
        if (s<25.5) return 331.+(s-20.5)*15.6;
        if (s<28.) return 409.+(s-25.5)*(391./2.5);
        if (s<30.5) return 800.;
        if (s<32.) return 800.+(s-30.5)*(140./1.5);
        return 940.;
    }
    static double alternative(double s) {
        if (s<3.) return 213.+s*(32./3.);
        if (s<5.) return 245.+(s-3.)*32.5;
        if (s<8.) return 310.;
        if (s<11.) return 310.+(s-8.)*(490./3.);
        if (s<14.) return 800.;
        // Jump forward in the recording only. Advance every logical
        // tick through the rest of the working day and the return shift.
        return std::min(3'290.,3'171.+(s-14.)*12.);
    }
    void integrated(double seconds) {
        const bool closed=seconds<59.;
        const double s=seconds-(closed?25.:59.);
        world(closed);
        const bool dusk=!closed && s>=14.;
        const double moment=closed?morning(s):alternative(s);
        const auto tick=static_cast<U32>(moment);
        const auto phase=moment-tick;
        if (!image.capital || image.capital->tick!=tick) {
            while (global->city().transport.now()<tick) global->step();
            global->publish(image,capital_trip);
        }
        require(image.capital && image.tick+1==tick && image.capital->tick==tick &&
                image.regions.population==30'000'000 && image.local.agents==11'840'000 &&
                image.planned==closed && image.capital->residents()==40'000,
                "world or clock mismatch in recording");
        auto& f=*image.capital;
        const auto focus=street_focus(f.where(capital_trip,phase),4.);
        scene.lighting=dusk?1u:0u;
        const bool leaving=dusk && s>=22.;
        if (closed && s<5.5) fly(heart,city_zoom,focus,street_zoom,s/5.25);
        else if (leaving) {
            // At the end hold the last physical position as a stable
            // geographical anchor while zooming through the atmosphere.
            if (s<23.) departure=focus;
            fly(departure,street_zoom,departure,cam.lens().max_zoom,(s-22.)/10.);
            scene.map.enabled=false;
        } else {
            cam.focus(focus);
            cam.set_zoom(street_zoom);
        }
        const bool show=(!closed || s>=5.25) && !leaving;
        paint(start+seconds,f,phase,show?capital_trip:UINT32_MAX,show);
        if (leaving && s>=32.) ++orbital_frames;
        const auto& m=image.team;
        if (closed) {
            if (tick==310) {
                auto p=f.find(capital_trip);
                require(f.closed && p && p->queued() && p->waited==16 && !m.arrived &&
                        image.track.ticket==34233,"wrong north queue");
                delayed=true;
            }
            if (tick>=326 && tick<=329 && f.find(capital_trip)) bridge=true;
            if (tick==800) {
                require(image.track.finish==402 && m.value==1588 && !m.finish && m.forecast==940,
                    "incorrect missed deadline");
                late=true;
            }
            if (tick==940) {
                require(m.finish==940 && m.value==2146,"incorrect delayed completion");
                complete=true;
            }
        } else {
            if (tick==310) {
                require(!f.closed && image.track.finish==243 && m.arrived==4 && m.value==264 &&
                        m.forecast==781,"incorrect open history");
                early=true;
            }
            if (tick==800) {
                require(m.finish==781 && m.value==2146 && !m.forecast,"incorrect timely completion");
                timely=true;
            }
            if (dusk) {
                require(f.leg && !image.track.ticket && m.finish==781 && global->world->freight[0].received==100'000,
                    "return shift changed receipts");
                if (f.find(capital_trip)) returning=true;
                if (image.track.finish!=UINT64_MAX && image.track.finish>=3'171) arrived=true;
                ++dusk_frames;
            }
        }
    }
    Frame departure=heart;
public:
    explicit CityFilm(Scene& view,Frame previous)
        :scene(view),cam(view.camera),from(previous),city_zoom(grid.zoom_for(cam,1.45)),
         street_zoom(grid.zoom_for(cam,64.)),crowd(std::make_unique<Crowd>(plan->roads)) {
        scene.marker=false;
        scene.map.enabled=false;
        scene.chart.enabled=false;
        scene.lighting=0;
        scene.grouped=true;
    }
    void frame(double t) {
        if (t-start<25.) independent(t-start);
        else integrated(t-start);
    }
    U32 boundary() const {return crowd?crowd->view.tick:image.capital->tick;}
    std::size_t active() const {return crowd?crowd->view.active.size():image.capital->active.size();}
    bool closed() const {return crowd?crowd->view.closed:image.capital->closed;}
    void verify() const {
        require(delayed && early && timely && late && complete && returning && arrived && bridge &&
            queue_frames && street_frames && team_frames && orbital_frames && dusk_frames,
            "missing city sequence checkpoint");
        std::cerr<<"street_queue_frames="<<queue_frames<<" street_motion_frames="<<street_frames
                 <<" team_frames="<<team_frames<<" dusk_frames="<<dusk_frames
                 <<" final_orbit="<<orbital_frames<<" city_max_passes="<<passes
                 <<" global_row="<<capital_trip<<" arrival=243,402 complete=781,940 home=1\n";
    }
};
} // namespace lab::city
