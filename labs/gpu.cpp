#include "edit_check.hpp"
#include "inspector.hpp"
#include "shift_panel.hpp"
#include "street_panel.hpp"
#include "visit_panel.hpp"
#include <filesystem>
#include <sstream>

namespace {
using namespace lab;
namespace fs = std::filesystem;
using U32 = std::uint32_t;

void capture(d3d11::Renderer& gpu,Viewport size,const fs::path& file) {
    auto data = gpu.readback();
    std::ofstream out(file,std::ios::binary);
    auto word = [&](std::uint32_t n){out.write(reinterpret_cast<char*>(&n),4);};
    auto half = [&](std::uint16_t n){out.write(reinterpret_cast<char*>(&n),2);};
    const auto bytes = size.width*size.height*4;
    out.write("BM",2); word(54+bytes); word(0); word(54);
    word(40); word(size.width); word(0u-size.height); half(1); half(32);
    word(0); word(bytes); word(2835); word(2835); word(0); word(0);
    for (auto& pixel : data)
        pixel = (pixel&0xff00ff00u)|((pixel&255)<<16)|((pixel>>16)&255);
    out.write(reinterpret_cast<char*>(data.data()),bytes);
    out.close();
    require(out.good(),"capture write failed");
}
void city_stills(d3d11::Renderer& gpu,Scene& scene) {
    const auto size=scene.camera.viewport();
    auto& district=scene.city_site;
    auto& list=district.places;
    std::cout<<"plots="<<district.view.coverage().plots<<" cells="<<district.view.coverage().cells
        <<" homes="<<list.homes.size()<<" wells="<<list.wells.size()<<" gates="<<list.gates.size()
        <<" image_bytes="<<scene.city_layer.bytes()<<'\n';
    scene.marker=false;
    auto frame=[&](const char* name,U32 id,double tile,double raise=0.) {
        Point p{};
        if (id) p=city::center(district.plan.find(id)->plot);
        const auto offset=city::grid.offset(p)+Point{0,raise};
        scene.camera.focus(Frame{terrain::crossing_frame.surface(offset,terrain::radius),
            terrain::crossing_frame.up()});
        scene.camera.set_zoom(city::grid.zoom_for(scene.camera,tile));
        require(scene.prime_terrain(),"city ground not ready");
        scene.render(1.3,128,128);
        const auto path=std::string("city-")+name+".bmp";
        const auto& st=scene.city_layer.stats;
        std::cout<<"capture="<<path<<" id="<<id<<" grid_x="<<p.x<<" grid_y="<<p.y
            <<" detail="<<st.detail<<" candidates="<<st.returned<<" visible="<<st.submitted
            <<" draws="<<gpu.stats().draw_calls<<" quads="<<gpu.stats().instances<<std::endl;
        capture(gpu,size,path);
    };
    frame("valley",0,1.15);
    frame("walls",0,2.2);
    frame("center",0,4.8);
    frame("crown",list.landmarks[2],64,18);
    frame("garden",list.landmarks[2],23,20);
    frame("blend",list.landmarks[2],12);
    frame("gate",list.gates[list.gates.size()/2],48,9);
    frame("rampart",list.gates[1],18,16);
    frame("outskirts",list.towers.back(),21);
    frame("street",list.homes[list.homes.size()/2],64,7);
    frame("bridge",0,36);
    std::cout<<"result=PASS\n";
}
void street_stills(d3d11::Renderer& gpu,Scene& scene) {
    using namespace lab::city;
    const auto viewport=scene.camera.viewport();
    Streets roads(scene.city_site.view,Streets::Width::narrow);
    StreetDay closed(roads),normal(roads,100'000,false);
    StreetCapture pose(closed);
    StreetPanel panel;
    StreetFrame f;
    scene.marker=false;
    const auto show=[&](std::string name,Point focus,double tile,U32 watch=UINT32_MAX,bool hud=true) {
        auto& cam=scene.camera;
        cam.focus(street_focus(focus));
        cam.set_zoom(grid.zoom_for(cam,tile));
        scene.selected=watch==UINT32_MAX?0:Scene::street_id+watch;
        require(scene.prime_terrain(),"missing street terrain");
        scene.render(1.3,128,128,nullptr,.5,{},&f);
        if (hud) {
            panel.invalidate();
            panel.render(gpu,viewport,&f,watch,0);
        }
        if (watch!=UINT32_MAX) {
            require(scene.pointer && scene.selected_group,"missing commuter");
            const auto at=cam.project(street_focus(f.where(watch,.5)).center()).pixel;
            bool found=false;
            for (int y=-30;y<=1 && !found;++y)
                for (int x=-4;x<=4 && !found;++x)
                    found=scene.pick(static_cast<U32>(at.x+x),static_cast<U32>(at.y+y))==scene.selected;
            require(found,"cannot pick commuter");
        }
        require(scene.streets.accounted==scene.represented && scene.figures<=scene.represented &&
            scene.represented<=f.active.size(),"display count");
        std::cout<<"capture="<<name<<" tick="<<f.tick<<" closed="<<f.closed
            <<" main_line="<<f.lines[0]+f.lines[1]<<" north_line="<<f.lines[2]+f.lines[3]
            <<" moving="<<f.count.moving<<" queued="<<f.count.queued<<" visible="<<scene.represented
            <<" icons="<<scene.figures<<" selected="<<watch<<" group="<<scene.selected_group
            <<" quads="<<gpu.stats().instances<<std::endl;
        capture(gpu,viewport,"streets-"+name+".bmp");
    };
    auto advance=[&](StreetDay& day,U32 tick){
        while (day.now()<tick) day.step();
        pose.copy(day,f);
    };
    advance(closed,700);
    const Point north{0,-62},main{0,2};
    const auto north_count=f.lines[2]+f.lines[3];
    require(f.closed && north_count,"no diversion");
    const auto digest=closed.digest();
    auto person=std::find_if(f.active.begin(),f.active.end(),[](const Stride& a){
        return a.queued() && a.y==-62 && std::abs(a.x)==2;
    });
    require(person!=f.active.end(),"no queue witness");
    auto selected=person->id;
    pose.copy(closed,f,selected);
    show("north",north,64);
    show("queue",north,64,selected);
    show("banks",{0,-30},14);
    show("avenues",main,5.6);
    show("valley",main,1.45);
    show("shut",main,64);
    scene.grouped=false;
    show("ungrouped",north,64,selected,false);
    require(scene.figures==scene.represented && scene.selected_group==1,"missing ungrouped people");
    scene.grouped=true;
    require(closed.digest()==digest && closed.now()==700,"camera changed the simulation");
    advance(normal,700);
    require(!f.closed && north_count>f.lines[2]+f.lines[3] && normal.people==closed.people,
        "unpaired policy comparison");
    show("open",main,64);
    show("relief",north,64);
    advance(closed,3550);
    auto commuter=f.next(UINT32_MAX);
    require(commuter!=UINT32_MAX && !f.closed && f.leg,"no returning traveler");
    pose.copy(closed,f,commuter);
    scene.lighting=1;
    show("evening",main,29);
    show("return",f.where(commuter,.5),64,commuter);
    scene.lighting=2;
    show("quay",north,48,UINT32_MAX,false);
    std::cout<<"result=PASS\n";
}
void capital_stills(d3d11::Renderer& gpu,Scene& scene) {
    using namespace lab::city;
    const auto viewport=scene.camera.viewport();
    StreetPanel panel;
    TrafficFrame snapshot;
    scene.marker=false;
    scene.map.enabled=true;
    for (const bool closed:{true,false}) {
        TrafficRun run(closed,30'000'000,false,0,true,true,true,true);
        const auto advance=[&](U32 goal) {
            while (run.city().transport.now()<goal) run.step();
            run.publish(snapshot,capital_trip);
            require(snapshot.capital && snapshot.capital->tick==goal &&
                snapshot.capital->team.id==capital_trip/4 && snapshot.local.agents==11'840'000 &&
                snapshot.regions.population==30'000'000,"missing integrated population");
        };
        const auto show=[&](std::string name,double tile,bool follow=true,Point point={0,-62}) {
            auto& f=*snapshot.capital;
            auto& camera=scene.camera;
            auto before=run.world->workshops->signature();
            auto focus=follow?f.where(capital_trip,0.):point;
            camera.focus(street_focus(focus,follow?4.:0.));
            camera.set_zoom(tile?grid.zoom_for(camera,tile):17.7);
            scene.selected=follow?Scene::street_id+capital_trip:0;
            require(scene.prime_terrain(),"missing integrated terrain");
            scene.render(1.4,128,128,&snapshot,0.);
            if (follow) require(scene.team_visible && scene.pointer,"missing integrated team badge");
            if (tile) {
                panel.invalidate();
                panel.render(gpu,viewport,&f,follow?capital_trip:UINT32_MAX,0);
                require(scene.streets.accounted==scene.represented && scene.figures<=scene.represented,
                    "incorrect integrated render counts");
            } else require(scene.map.drawn && scene.map.settled()+snapshot.regions.in_transit==
                           snapshot.regions.population,"incomplete orbital census");
            require(run.world->workshops->signature()==before && run.city().transport.now()==f.tick,
                "camera advanced shared simulation");
            std::cout<<"capture="<<name<<" tick="<<f.tick<<" closed="<<f.closed<<" leg="<<f.leg
                <<" moving="<<f.count.moving<<" queued="<<f.count.queued<<" visible="<<scene.represented
                <<" icons="<<scene.figures<<" selected="<<scene.selected<<" group="<<scene.selected_group
                <<" wait="<<snapshot.track.wait<<" work="<<f.team.value<<" finished="<<f.team.finish
                <<" target="<<f.team.goal<<" forecast="<<f.team.forecast<<" address="<<focus.x<<","<<focus.y
                <<std::endl;
            capture(gpu,viewport,"capital-"+name+".bmp");
        };
        scene.lighting=0;
        if (closed) {
            advance(170);
            show("door",64);
            advance(235);
            show("avenue",42);
        }
        advance(capital_stop);
        require(snapshot.capital->closed==closed && snapshot.planned==closed,"wrong capital policy");
        if (closed) {
            auto j=snapshot.capital->find(capital_trip);
            require(j && j->queued() && j->waited==16 && snapshot.track.ticket==capital_trip+1,
                "missing wait at north bridge");
            show("queue",64);
            show("banks",12,false,{0,-30});
            show("valley",1.55,false,{0,0});
            show("world",0,false);
            advance(328);
            show("bridge",64);
        } else {
            require(snapshot.track.finish==243 && snapshot.team.forecast==781,"missing timely arrival");
            show("open",64);
        }
        advance(800);
        require(snapshot.team.finish==(closed?0:781) && snapshot.team.forecast==(closed?940:0),
            "wrong team progress");
        show(closed?"late":"timely",64);
        if (closed) {
            advance(940);
            show("finished",64);
            advance(3220);
            require(snapshot.capital->leg && !snapshot.track.ticket,"wrong return shift");
            scene.lighting=1;
            show("homeward",64);
        }
    }
    std::cout<<"result=PASS\n";
}
void visit_stills(d3d11::Renderer& gpu,Scene& scene) {
    const auto site=scene.remote_begin+(scene.primary_sites-scene.remote_begin)/2;
    auto& e=scene.editor;
    e.site=site;
    e.active=e.hide_guide=true;
    const auto anchor=scene.ports[site].anchor;
    const auto size=scene.camera.viewport();
    scene.camera.focus(Frame(anchor));
    scene.camera.set_zoom(.86);
    for (U32 i=0;i<24;++i) {
        scene.render(1.3,128,128);
        if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
    }
    require(scene.start_visits(),"no visit site");
    auto& t=*scene.trial;
    visits::Panel panel;
    const auto image=[&](std::string name) {
        scene.render(1.3,128,128);
        panel.render(gpu,size,t);
        auto file="zoom-visits-"+name+".bmp";
        capture(gpu,size,file);
        const auto& p=t.plan;
        std::cout<<"capture="<<file<<" site="<<site<<" cohort="<<t.demand.size()
                 <<" tick="<<t.now()<<" people="<<scene.trial_people
                 <<" icons="<<scene.trial_clusters<<" lines="<<scene.trial_lines
                 <<" served="<<p.completed<<" queued="<<p.flow.counts().queued
                 <<" waiting="<<p.waiting<<" walking="<<p.walking
                 <<" base_served="<<t.original.completed<<" base_queued="<<t.original.flow.counts().queued
                 <<" base_wait="<<t.original.waiting<<" base_walk="<<t.original.walking<<'\n';
    };
    for (U32 i=0;i<34;++i) t.step();
    t.fraction=.5;
    image("before");
    require(scene.trial_people && scene.trial_clusters && scene.trial_people>=scene.trial_clusters &&
        t.original.outcome()==t.plan.outcome(),"inconsistent initial visits");
    Stopwatch rank;
    auto choice=scene.add_well();
    const auto ms=rank.ms();
    require(choice.edit && !t.now() && scene.cache.changed_sites()==1,"no better well site");
    auto next=choice.edit->after->plot;
    std::cout<<"candidate_count="<<choice.tested<<" x="<<next.x<<" y="<<next.y
             <<" search_and_restart_ms="<<ms<<'\n';
    for (U32 i=0;i<34;++i) t.step();
    t.fraction=.5;
    image("after");
    const auto moment=t.plan.flow.snapshot().visits;
    const auto outcome=t.plan.outcome();
    scene.grouped=false;
    scene.render(1.3,128,128);
    require(scene.trial_people==scene.trial_clusters && moment==t.plan.flow.snapshot().visits &&
        outcome==t.plan.outcome(),"presentation changed live visits");
    scene.grouped=true;
    t.fraction=0;
    while (t.running()) t.step();
    require(t.plan.outcome()==choice.result && t.original.outcome()==choice.original &&
        choice.result<choice.original,"candidate forecast mismatch");
    image("finished");
    require(scene.history(false) && !scene.cache.changed_sites() && !t.now(),"undo lost");
    while (t.running()) t.step();
    require(t.original.outcome()==t.plan.outcome() && t.plan.outcome()==choice.original,
        "undo changed door locations or departure times");
    require(scene.history(true) && !t.now(),"redo lost");
    while (t.running()) t.step();
    require(t.plan.outcome()==choice.result,"redo changed the visit forecast");
    std::cout<<"service_plan=1 undo=1 redo=1 same_cohort=1 result=PASS\n";
}
void mark_stills(d3d11::Renderer& gpu,Scene& scene) {
    auto& board=scene.markings;
    auto& stream=scene.stream;
    const auto size=scene.camera.viewport();
    const auto center=unit(Vec{1,1,1});
    board.preview=false;
    auto settle=[&](Vec focus,double zoom) {
        scene.camera.focus(Frame(focus));
        scene.camera.set_zoom(zoom);
        for (unsigned i=0;i<96;++i) {
            const auto n=stream.stats().loaded;
            scene.draw_terrain(128,128,{});
            if (stream.stats().loaded==n && !stream.stats().fallbacks && !stream.backlog()) return;
        }
        throw std::runtime_error("surface pages not converged");
    };
    auto take=[&](double z,const std::string& name) {
        settle(center,z);
        capture(gpu,size,"zoom-marks-"+name+".bmp");
        auto pixels=gpu.readback();
        require(std::none_of(pixels.begin(),pixels.end(),[](auto c){return c==rgba(0xff00ff);}),
            "diagnostic terrain pixel");
        return pixels;
    };
    constexpr double closeup=.6;
    const auto original=take(closeup,"original");
    board.toggle(stream);
    auto stroke=[&](double metres,U32 ink) {
        board.ink=std::max(1u,ink);
        require(board.place(stream,center,metres/scene.camera.radius(),!ink),"empty brush");
    };
    stroke(1'200'000,1);
    stroke(700'000,2);
    stroke(260'000,3);
    const auto globe=take(17.7,"globe");
    const auto continent=take(13.9,"district");
    stroke(35.,1);
    stroke(15.,0);
    const auto marked=take(closeup,"near");
    auto diff=[](const auto& a,const auto& b) {
        U64 count=0;
        for (std::size_t i=0;i<a.size();++i) count+=a[i]!=b[i];
        return count;
    };
    const auto index=(size.height/2)*size.width+size.width/2;
    require(marked[index]==original[index] && diff(original,marked)>1000,"incorrect central erase");
    // In a band comfortably inside the annulus, independently assert every
    // pixel across all three cube faces. Terrain shading is off at z=.6.
    std::array<U64,6> coverage{};
    for (U32 y=0;y<size.height;++y) for (U32 x=0;x<size.width;++x) {
        auto p=scene.camera.pick({x+.5,y+.5});
        require(p.has_value(),"missing near surface");
        const auto distance=length(*p-center)*scene.camera.radius();
        if (distance>=19 && distance<=31) {
            const auto face=Cell::locate(*p,20).face;
            ++coverage[static_cast<U32>(face)];
            require(marked[y*size.width+x]==scene.art.banks[3][7],"mark split at seam");
        }
    }
    require(coverage[0] && coverage[2] && coverage[4],"missing corner faces");
    std::ostringstream buffer(std::ios::binary);
    ArchiveWriter writer(buffer,marks::schema,ArchivePacking::compact);
    marks::write(writer,board.current());
    writer.finish();
    const auto archive=buffer.str();
    require(board.travel(stream,false) && board.current().at(center)==1,"bad paint undo");
    settle(center,closeup);
    require(gpu.readback()[index]==scene.art.banks[3][7],"undo did not refresh terrain");
    require(board.travel(stream,true),"paint redo");
    settle(center,closeup);
    require(marked==gpu.readback(),"redo changed terrain");
    const auto evictions=stream.stats().evicted;
    for (U32 i=0;i<96 && stream.stats().evicted-evictions<Scene::slots;++i) {
        const auto t=static_cast<double>(i)*2.3999632297;
        settle(-center+Vec{std::cos(t),std::sin(t),.02*i-.9}*.32,6.);
    }
    const auto replaced=stream.stats().evicted-evictions;
    require(replaced>=Scene::slots,"insufficient cache churn");
    settle(center,closeup);
    require(marked==gpu.readback(),"cache eviction changed marks");
    stroke(25.,2);
    std::istringstream in(archive,std::ios::binary);
    ArchiveReader reader(in,marks::limits);
    board.read(stream,reader);
    settle(center,closeup);
    require(marked==gpu.readback() && !board.dirty(),"surface restore diverged");
    settle(center,13.9);
    require(continent==gpu.readback(),"small stroke changed distant texels");
    settle(center,17.7);
    require(globe==gpu.readback(),"local edit changed distant globe");
    board.toggle(stream);
    settle(center,closeup);
    require(original==gpu.readback(),"cannot hide marks");
    std::cout<<"marked_pixels="<<diff(marked,original)<<" px="<<coverage[0]
        <<" py="<<coverage[2]<<" pz="<<coverage[4]<<" evicted="<<replaced
        <<" runs="<<board.current().runs()<<" archive_bytes="<<archive.size()
        <<" undo=1 redo=1 restore=1 hide=1 result=PASS\n";
}
void shift_stills(d3d11::Renderer& gpu,Scene& scene,bool basins) {
    TrafficRun run(true,30'000'000,false,0,true,true,basins);
    const auto size=scene.camera.viewport();
    TrafficFrame state;
    daily::ShiftPanel panel;
    for (U32 i=0;i<124;++i) run.step();
    run.publish(state,sample_trip);
    const auto place=state.local.suggested;
    require(place!=UINT32_MAX && !state.local.trips.empty(),"no occupied local streets");
    const auto& data=state.local;
    auto at=data.focus;
    const auto frame=Frame(scene.map.center(place));
    scene.camera.focus(frame);
    auto draw=[&](double zoom,const std::string& label) {
        scene.camera.set_zoom(zoom);
        for (U32 n=0;n<100;++n) {
            scene.render(12.4,128,128,&state,.52);
            if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
        }
        const auto chosen=(scene.selected&Scene::kind)==Scene::resident_id?
            scene.selected&Scene::number:UINT32_MAX;
        panel.render(gpu,size,data,zoom<5.2,chosen);
        auto file=(basins?"zoom-basins-":"zoom-shifts-")+label+".bmp";
        capture(gpu,size,file);
        std::cout<<"capture="<<file<<" selected="<<chosen<<" site="<<place
                 <<" tick="<<data.tick<<" local_agents="<<data.agents
                 <<" workers="<<at.count()<<" village_traffic="<<data.trips.size()<<" represented="<<scene.represented
                 <<" figures="<<scene.figures<<" active_markers="<<scene.local_markers
                 <<" phase="<<at.phase<<" cumulative="<<data.totals.arrived<<'\n';
    };
    scene.selected=Scene::district_id+place;
    draw(17.7,"globe");
    require(scene.local_markers && scene.local_members && scene.pointer,"missing active towns");
    scene.selected=0;
    draw(1.15,"streets");
    auto traveler=std::find_if(data.trips.begin(),data.trips.end(),[](const Journey& j){
        return j.stage==Stage::moving && j.node==3;
    });
    if (traveler==data.trips.end()) traveler=data.trips.begin();
    const auto id=static_cast<U32>(traveler->request.id);
    scene.selected=Scene::resident_id+at.agents.begin+id;
    draw(.47,"resident");
    require(scene.pointer && scene.represented && scene.selected_group,"selected traveller disappeared");
    bool hit=false;
    const auto p=*scene.pointer;
    for (int y=10;y<120 && !hit;++y) for(int x=-15;x<=15;++x) {
        const auto px=static_cast<int>(p.x)+x,py=static_cast<int>(p.y)+y;
        if (px<0 || py<0 || px>=int(size.width) || py>=int(size.height)) continue;
        if (scene.pick(static_cast<U32>(px),static_cast<U32>(py))==scene.selected) {hit=true;break;}
    }
    require(hit,"cannot pick selected resident");
    const auto summary=data.totals;
    scene.grouped=false;
    draw(.47,"individual");
    require(scene.represented==scene.figures && scene.pointer && summary==data.totals,
        "grouping changed local trips");
    scene.grouped=true;
    for (U32 t=0;t<daily::limit && !daily::Memory::from(data.people[id]).count;++t) {
        run.step();
        run.publish(state,sample_trip,place);
    }
    const auto item=daily::Memory::from(data.people[id]);
    require(item.count && !data.find(id),"resident never reached destination");
    draw(.47,"arrived");
    require(scene.pointer.has_value(),"missing arrived resident");
    std::cout<<"local_person="<<at.agents.begin+id+1<<" arrival="<<item.arrival
             <<" waited="<<item.wait<<" pick=1 result=PASS\n";
}
void verify_walking(Scene& scene,d3d11::Renderer& gpu,U32 site) {
    auto& e=scene.editor;
    e={};
    e.active=e.routes=true;
    e.site=site;
    e.style=Village::fountain;
    scene.selected=0;
    scene.camera.focus(Frame(scene.ports[site].anchor));
    scene.camera.set_zoom(1.15);
    for (int pass=0;pass<6;++pass) scene.render(1.3,128,128);
    auto* village=scene.worksite();
    require(village,"cannot test local access");
    const auto lot=edit_check::vacant(scene);
    e.cursor=lot;
    scene.render(1.3,128,128);
    const auto before=e.effort;
    const auto path=e.steps;
    require(!path.empty() && before>0,"no walking route to the original well");
    capture(gpu,scene.camera.viewport(),"zoom-walk-before.bmp");
    auto start=scene.camera.project(village->foot(path.front())).pixel;
    e.style=Village::street;
    e.cursor=start;
    require(scene.edit_at(start,false,false),"cannot place road");
    scene.render(1.3,128,128);
    const auto faster=e.effort;
    require(faster<before && village->paths->cells()[path.front()].effort==1,
        "street did not reduce path cost");
    const auto road_bytes=edit_check::save(scene.cache,site);
    VillageCache streets;
    require(edit_check::restore(scene,streets,road_bytes)==site,"cannot recover street");
    streets.begin(1);
    auto* rebuilt=streets.get(scene.art,scene.ports[site].anchor,site);
    std::vector<U32> scratch;
    require(rebuilt && rebuilt->walk(scene.camera,start,scratch)==faster && scratch==e.steps,
        "rebuilt street path differs");
    require(scene.history(false),"street undo failed");
    e.cursor=lot;
    e.style=Village::fountain;
    scene.render(1.3,128,128);
    require(e.effort==before && e.steps==path,"stale path after undo");
    require(scene.edit_at(lot,false,false),"cannot place well");
    scene.render(1.3,128,128);
    require(e.effort==0 && e.steps.size()==1,"new well not usable");
    const auto affected=village->paths->affected().size();
    e.cursor=scene.camera.project(village->foot(path[path.size()/3])).pixel;
    scene.render(1.3,128,128);
    capture(gpu,scene.camera.viewport(),"zoom-walk-after.bmp");
    auto saved=edit_check::save(scene.cache,site);
    require(edit_check::restore(scene,streets,saved)==site,"cannot restore new well");
    streets.begin(1);
    auto* restored=streets.get(scene.art,scene.ports[site].anchor,site);
    require(restored && restored->walk(scene.camera,lot,scratch)==0 &&
        std::ranges::equal(restored->paths->labels(),village->paths->labels()),
        "reconstructed well access differs");
    require(scene.history(false),"cannot undo well");
    e.cursor=lot;
    scene.render(1.3,128,128);
    require(e.effort==before && e.steps==path && scene.history(true),"cannot replay well");
    scene.render(1.3,128,128);
    require(e.effort==0 && scene.history(false),"cannot reset well");
    std::cout<<"walking_before="<<before<<" grid_steps="<<path.size()-1
             <<" road_cost="<<faster<<" well_cost=0 changed_samples="<<affected
             <<" grid="<<village->paths->grid().size()<<" undo_redo_restored=1\n";
    scene.selected=0;
    scene.editor={};
}

void stills(d3d11::Renderer& gpu,Scene& scene,bool large) {
    const auto size = scene.camera.viewport();
    for (auto z : {scene.camera.zoom(),2.35,4.3,7.6,12.4,15.9,17.7}) {
        scene.camera.set_zoom(z);
        unsigned count = 0;
        for (;count<180;++count) {
            scene.render(1.3,128,128);
            if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
            if (scene.stream.stats().budget_limited && !scene.stream.backlog()) break;
        }
        const auto stats = scene.stream.stats();
        const auto filename = "zoom-"+std::to_string(static_cast<int>(std::round(100*z)))+".bmp";
        std::cout << "capture=" << filename << " frames=" << count+1 << " pages=" << stats.draws
                  << " pending=" << stats.pending << " fallback=" << stats.fallbacks
                  << " limited=" << stats.budget_limited << " instances=" << gpu.stats().instances << '\n';
        capture(gpu,size,filename);
    }
    const auto remote=scene.primary_sites-scene.remote_begin;
    const auto site=scene.remote_begin+remote/2;
    const auto where=scene.ports[site].anchor;
    scene.camera.focus(Frame(where));
    for (auto z:{2.6,1.52,.0}) {
        scene.camera.set_zoom(z);
        for (unsigned pass=0;pass<100;++pass) {
            scene.render(1.3,128,128);
            if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
        }
        const auto name="zoom-site-"+std::to_string(static_cast<unsigned>(z*100))+".bmp";
        capture(gpu,size,name);
    }
    scene.cache.begin(1);
    const auto* district=scene.cache.get(scene.art,where,site);
    require(district!=nullptr,"no settlement");
    const auto signature=district->serial;
    const auto buildings=district->houses;
    const auto grid=district->plan.grid().snapshot();
    for (U32 i=1;i<=72;++i) {
        scene.cache.begin(1);
        const auto id=(site+i)%static_cast<U32>(scene.ports.size());
        require(scene.cache.get(scene.art,scene.ports[id].anchor,id)!=nullptr,"cannot build site");
    }
    scene.cache.begin(1);
    auto* rebuilt=scene.cache.get(scene.art,where,site);
    require(rebuilt && rebuilt->serial==signature && rebuilt->plan.grid().snapshot()==grid &&
        scene.cache.size()==64,"site changed after eviction");
    std::cout<<"settlements="<<scene.ports.size()<<" primary="<<scene.primary_sites<<" primary_remote="<<remote<<" sample="<<site
             <<" houses="<<buildings<<" plots="<<grid.size()<<" rebuilt="<<signature<<'\n';
    scene.editor.active=true;
    scene.editor.site=site;
    scene.camera.set_zoom(1.15);
    for (unsigned i=0;i<60;++i) {
        scene.render(1.3,128,128);
        if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
    }
    const auto before=rebuilt->plan.records();
    const auto pos=edit_check::vacant(scene);
    scene.editor.cursor=pos;
    scene.render(1.3,128,128);
    require(scene.editor.hover && scene.editor.result.accepted() &&
        rebuilt->plan.records()==before,"preview mutated site");
    capture(gpu,size,"zoom-edit.bmp");
    require(scene.edit_at(pos,false,false),"cannot place");
    const auto placed=rebuilt->plan.records();
    scene.render(1.3,128,128);
    require(scene.editor.hover && scene.editor.result.error==PlacementError::occupied &&
        !scene.edit_at(pos,false,false) && rebuilt->plan.records()==placed,"overlap accepted");
    capture(gpu,size,"zoom-conflict.bmp");
    auto pick=edit_check::hit(scene,pos,Village::added);
    require(scene.edit_at(pick,true,false) && scene.editor.moving==Village::added,"cannot select");
    const auto moved=edit_check::vacant(scene);
    require(scene.edit_at(moved,false,false),"move rejected");
    const auto after=rebuilt->plan.records();
    require(after!=placed && scene.history(false) && rebuilt->plan.records()==placed &&
        scene.history(false) && rebuilt->plan.records()==before && !scene.cache.changed_sites(),
        "undo to baseline failed");
    require(scene.history(true) && scene.history(true) && rebuilt->plan.records()==after,
        "redo did not restore move");
    scene.render(1.3,128,128);
    require(scene.edit_at(edit_check::hit(scene,moved,Village::added),false,true) &&
        rebuilt->plan.records()==before && scene.history(false),"demolition failed");
    const auto saved=edit_check::save(scene.cache,site);
    const auto built=scene.cache.built();
    for (U32 i=1;i<=72;++i) {
        scene.cache.begin(1);
        const auto id=(site+i)%static_cast<U32>(scene.ports.size());
        require(scene.cache.get(scene.art,scene.ports[id].anchor,id)!=nullptr,"cannot evict");
    }
    scene.cache.begin(1);
    auto* recovered=scene.worksite();
    require(recovered && recovered->plan.records()==after && !recovered->plan.can_undo() &&
        scene.cache.built()>built+72 && edit_check::save(scene.cache,site)==saved,"edits lost on eviction");
    VillageCache loaded;
    require(edit_check::restore(scene,loaded,saved)==site,"wrong focus");
    loaded.begin(1);
    require(loaded.get(scene.art,where,site)->plan.records()==after,"edits lost on load");
    auto damaged=saved;
    damaged[damaged.size()/2]^=1;
    for (const auto& corrupt:{saved.substr(0,saved.size()-1),damaged,saved+"x"}) {
        bool rejected=false;
        try { edit_check::restore(scene,loaded,corrupt); }
        catch (const std::exception&) { rejected=true; }
        require(rejected && edit_check::save(loaded,site)==saved &&
           loaded.get(scene.art,where,site)->plan.records()==after,"failed load changed state");
    }
    std::cout<<"site_edits=place+pick+move+remove+undo+redo+evict+reload archive_bytes="<<saved.size()
             <<" rejected_bad_archives=3\n";
    verify_walking(scene,gpu,site);
    scene.editor={}; scene.selected=0;
    Crossing crossing(42);
    for (int i=0;i<141;++i) crossing.step(true);
    TrafficFrame state;
    extract(crossing,state);
    for (auto z : {14.9,12.4,10.5,7.6,4.2,1.3,IsoGrid{}.zoom_for(scene.camera)}) {
        scene.camera.focus(terrain::crossing_frame);
        scene.camera.set_zoom(z);
        for (unsigned count=0;count<180;++count) {
            scene.render(14.,128,128,&state,.4);
            if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
        }
        const auto name = "zoom-crossing-"+std::to_string(static_cast<int>(z*10))+".bmp";
        capture(gpu,size,name);
        std::cout << "capture=" << name << " sent=" << state.sent << " arrived=" << state.arrived
                  << " moving=" << state.counts.moving << " queued=" << state.counts.queued
                  << " instances=" << gpu.stats().instances << " grouped=" << scene.figures
                  << " represented=" << scene.represented << '\n';
        if (z<0.) {
            const auto grouped=scene.figures,all=scene.represented;
            require(grouped && grouped<all && !scene.crowd.groups().empty(),"no grouping");
            scene.selected=Scene::trip_id+state.agents[scene.crowd.groups().front().key].id;
            scene.render(14.,128,128,&state,.4);
            require(scene.selected_group>0 && scene.pointer,"cannot prioritize selected trip");
            scene.grouped=false;
            scene.selected=0;
            scene.render(14.,128,128,&state,.4);
            require(scene.represented==scene.figures,"full draw has missing members");
            capture(gpu,size,"zoom-crossing-raw.bmp");
            scene.grouped=true;
        }
    }
    {
        TrafficRun run(true,0,false,2);
        for (unsigned i=0;i<=209;++i) run.step();
        run.publish(state,sample_trip);
        auto& service=state.ferry;
        require(service.count==2 && service.aboard && service.waiting && service.next==220,
                "missing simultaneous ferry trips");
        scene.camera.focus(Frame(terrain::crossing_frame.surface(
            terrain::crossing_offset(31.5,40.),scene.camera.radius()),terrain::crossing_frame.up()));
        scene.camera.set_zoom(.12);
        scene.selected=Scene::trip_id+service.sailing[0].id;
        for (unsigned count=0;count<180;++count) {
            scene.render(20.9,128,128,&state,.35);
            if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
        }
        require(scene.on_boats==service.aboard && scene.selected_group==service.sailing[0].count &&
                scene.pointer,"passengers not represented");
        capture(gpu,size,"zoom-ferry.bmp");
        std::cout<<"capture=zoom-ferry.bmp boarded="<<service.aboard<<" next="<<*service.next
                 <<" waiting="<<service.waiting<<" vessels="<<service.count<<'\n';
        scene.selected=0;
    }
    if (large) {
        TrafficRun run(true,30'000'000,false,0,true);
        for (unsigned t=0;t<141;++t) run.step();
        run.publish(state,sample_trip);
        const auto& census=state.regions;
        require(census.residents.size()==WorldMap::capacity && census.in_transit,
            "invalid census frame");
        for (auto z:{17.7,15.9,11.5,7.5,1.15}) {
            scene.camera.focus(z>14.?scene.shore:Frame(scene.ports[site].anchor));
            scene.camera.set_zoom(z);
            for (unsigned count=0;count<100;++count) {
                scene.render(14.,128,128,&state,.4);
                if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
            }
            require(scene.map.settled()+census.in_transit==30'000'000,
                "inconsistent census map");
            if (z>6.) require(scene.map.drawn,"no visible regional bins");
            const auto name="zoom-census-"+std::to_string(static_cast<unsigned>(std::round(z*100)))+".bmp";
            capture(gpu,size,name);
            std::cout<<"capture="<<name<<" bins="<<scene.map.drawn<<" links="<<scene.map.connections
                     <<" resident="<<scene.map.settled()<<" en_route="<<census.in_transit
                     <<" transfer_groups="<<census.journeys.size()<<'\n';
        }
        const auto it=std::max_element(census.journeys.begin(),census.journeys.end(),
            [](const auto& a,const auto& b){return a.history.size()<b.history.size();});
        require(census.geography && it!=census.journeys.end() && it->history.size()>=5,
            "missing spatial traces");
        const auto& flow=*it;
        const auto here=scene.map.position(census,flow,.4);
        scene.selected=Scene::convoy_id+static_cast<U32>(flow.id);
        scene.camera.focus(Frame(here));
        for (double z:{14.55,16.4}) {
            scene.camera.set_zoom(z);
            for (unsigned i=0;i<100;++i) {
                scene.render(14.,128,128,&state,.4);
                if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
            }
            auto p=scene.camera.project(here).pixel;
            require(scene.pick(static_cast<U32>(p.x),static_cast<U32>(p.y))==scene.selected &&
                scene.trail_dots && scene.convoy_marks==1,"lost convoy at zoom");
            capture(gpu,size,z<16.?"zoom-convoy.bmp":"zoom-convoy-far.bmp");
            std::cout<<"physical_ticket="<<flow.id<<" from="<<flow.from<<" to="<<flow.to
                     <<" occupied="<<flow.passengers<<" links="<<flow.history.size()
                     <<" zoom="<<z<<" trail_samples="<<scene.trail_dots<<" pick=1\n";
        }
        scene.selected=Scene::trip_id+sample_trip;
        for (auto tick:{141u,245u,520u,950u}) {
            while (run.city().transport.now()<tick) run.step();
            run.publish(state,sample_trip);
            const auto& team=state.team;
            scene.camera.focus(Frame(scene.tracked(state,.4),terrain::crossing_frame.up()));
            scene.camera.set_zoom(.55);
            for (unsigned i=0;i<100;++i) {
                scene.render(tick/10.,128,128,&state,.4);
                if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
            }
            require(scene.team_visible && team.time==tick && team.slots==7'500'000 &&
                (tick!=950 || team.finish),"incorrect team badge");
            auto name="zoom-work-"+std::to_string(tick)+".bmp";
            capture(gpu,size,name);
            std::cout<<"capture="<<name<<" team="<<team.id<<" arrived="<<team.arrived
                     <<" mask="<<team.mask<<" value="<<team.value<<" goal="<<team.target
                     <<" forecast="<<team.forecast<<" finish="<<team.finish<<" due="<<team.due
                     <<" completed="<<team.done<<" late="<<team.late<<'\n';
        }
        {
            ProofPanel panel;
            panel.open();
            // Render the real interface over a paused observation. Replay
            // runs on a private state. No input is sent to the main world.
            const auto until=Clock::now()+std::chrono::seconds(20);
            while (!panel.ready()) {
                require(Clock::now()<until,"evidence replay timeout");
                panel.render(gpu,size);
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            run.publish(state,panel.worker());
            scene.selected=Scene::trip_id+panel.worker();
            scene.camera.focus(Frame(scene.tracked(state,.4),terrain::crossing_frame.up()));
            for (unsigned i=0;i<100;++i) {
                scene.render(95.,128,128,&state,.4);
                if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
            }
            auto uploads_before=gpu.stats().uploaded_bytes;
            panel.render(gpu,size);
            const auto idle=gpu.stats().uploaded_bytes-uploads_before;
            capture(gpu,size,"zoom-reasons.bmp");
            auto original=gpu.readback();
            panel.tab();
            scene.render(95.,128,128,&state,.4);
            uploads_before=gpu.stats().uploaded_bytes;
            panel.render(gpu,size);
            const auto partial=gpu.stats().uploaded_bytes-uploads_before;
            require(gpu.readback()!=original && partial>idle,"evidence panel did not update");
            panel.choose(UINT32_MAX);
            scene.render(95.,128,128,&state,.4);
            panel.render(gpu,size);
            require(gpu.readback()==original,"evidence panel damaged previous frame");
            std::cout<<"witness="<<panel.worker()+1<<" idle_bytes="<<idle
                     <<" partial_bytes="<<partial<<" restored_equal=1\n";
        }
        scene.selected=0;
        // The last site uses bits above the old 24-bit object-id range.
        scene.editor.active=true;
        scene.editor.site=static_cast<U32>(scene.ports.size()-1);
        scene.camera.focus(Frame(scene.ports.back().anchor));
        scene.camera.set_zoom(1.52);
        scene.render(14.,128,128,&state);
        const auto p=edit_check::vacant(scene);
        require(scene.edit_at(p,false,false),"high site id rejected");
        scene.render(14.,128,128,&state);
        const auto at=edit_check::hit(scene,p,Village::added);
        require(scene.object_at(at)==Village::added && scene.history(false),
            "high site selection alias");
        scene.editor={};
        scene.selected=0;
        scene.chart.open(true);
        const auto& trip=*scene.chart.report;
        require(scene.chart.center(trip.selected.a)==scene.map.center(trip.selected.a) &&
            scene.chart.center(trip.selected.b)==scene.map.center(trip.selected.b),
            "land survey and traffic ids diverged");
        scene.camera.focus(trip.frame);
        scene.camera.set_zoom(scene.chart.zoom(scene.camera));
        require(trip.paths[0].found() && trip.paths[2].found() &&
                trip.paths[2].cost>trip.paths[0].cost,"no detour");
        for (U32 i=0;i<3;++i) {
            scene.chart.stage=i;
            for (unsigned count=0;count<100;++count) {
                scene.render(2.2,128,128,&state);
                if (!scene.stream.stats().fallbacks && !scene.stream.backlog()) break;
            }
            const auto& t=trip.paths[i];
            std::cout<<"survey_dm="<<survey::levels[i]<<" start="<<trip.selected.a
                     <<" end="<<trip.selected.b<<" cost="<<t.cost<<" stops="<<t.stops.size()
                     <<" cells="<<t.points.size()<<" marks="<<scene.drawn_route_points
                     <<" zoom="<<scene.camera.zoom()<<'\n';
            require(scene.drawn_route_points,"no route marks");
            capture(gpu,size,"zoom-route-"+std::to_string(i)+".bmp");
        }
        // With every non-terrain input fixed, the two shores must differ.
        // Restoring a stage must reproduce every pixel of the first view.
        scene.route_line=false;
        auto shore=[&](U32 stage) {
            scene.chart.stage=stage;
            for (int f=0;f<6;++f) scene.render(2.2,128,128,&state);
            return gpu.readback();
        };
        auto a=shore(0),b=shore(2);
        U64 diff=0;
        for (std::size_t i=0;i<a.size();++i) diff+=a[i]!=b[i];
        require(diff>100 && a==shore(0),"failed water surface refresh");
        std::cout<<"water_changed_pixels="<<diff<<" restored_equal=1"<<'\n';
        scene.route_line=true;
        scene.chart.stage=0;
        require(scene.chart.dispatch(true),"cannot start trial cargo");
        auto& preview=*scene.chart.delivery;
        preview.advance(0,11.75);
        scene.render(3.,128,128,&state);
        require(preview.sim.dispatched==48 && !preview.sim.delivered && scene.trial_marks,
                "trial opening");
        capture(gpu,size,"zoom-dispatch.bmp");
        scene.chart.stage=2;
        preview.advance(2,26.5);
        for (int f=0;f<10;++f) scene.render(5.,128,128,&state);
        require(preview.retired==48 && scene.retired_marks &&
            scene.trial_marks>scene.retired_marks,"missing active and retired paths");
        std::cout<<"water_trial old_occupants="<<preview.retired<<" marks="<<scene.trial_marks
                 <<" retired_marks="<<scene.retired_marks<<" dispatched="<<preview.sim.dispatched;
        capture(gpu,size,"zoom-exchange.bmp");
        preview.advance(2,133.);
        scene.render(8.,128,128,&state);
        capture(gpu,size,"zoom-receiving.bmp");
        preview.advance(2,235.);
        require(preview.sim.complete() && preview.sim.conserved(),"lost trial goods");
        std::cout<<" delivered="<<preview.sim.delivered<<" digest="<<preview.sim.digest<<'\n';
        std::cout<<"last_site="<<scene.ports.size()-1<<" token_capacity=65536 result=PASS\n";
    }
}
void performance(d3d11::Renderer& gpu, Scene& scene, U32 count, U32 density, U32 style) {
    const auto size = scene.camera.viewport();
    std::cout << "offscreen frames=" << count << " w=" << size.width << " h=" << size.height
              << " extra_sprites=" << density << " style=" << style << " warmup_frames=0 wait_each_frame=1\n";
    Samples frames,submit;
    Batch actors;
    actors.reserve(density);
    const auto agent = scene.art["dot"];
    const auto scale = style == 2 ? 2.f : 1.f;
    std::uint64_t sum = 0, peak = 0, fallbacks = 0;
    auto start = scene.camera.zoom();
    for (U32 i = 0; i < count; ++i) {
        Stopwatch timer;
        const double t = static_cast<double>(i)/(count-1);
        if (!density) {
            const double z = start + (17.7-start)*(.5-.5*std::cos(Scene::tau*t));
            scene.camera.set_zoom(z);
            scene.camera.focus(scene.shore.rotated({0,1,0},
                1.2*std::sin(t*Scene::tau)*terrain::ramp(14.7,17.5,z)));
        }
        scene.render(i/60.);
        if (density) {
            actors.begin(size.width,size.height);
            for (U32 j=0;j<density;++j) {
                const auto id = draw(42,j,177,0);
                const auto x = 2+(static_cast<unsigned>(id)+i)%(size.width-4);
                const auto y = 5+(static_cast<unsigned>(id>>32)+i/4)%(size.height-10);
                const auto& sprite = style ? scene.walkers[(j+i/6)%scene.walkers.size()] : agent;
                actors.add({sprite,{0,static_cast<std::int32_t>(y),j},
                    static_cast<float>(x),static_cast<float>(y),scale,scale,j%3});
            }
            gpu.sprites(actors.finish());
        }
        const auto cpu = timer.ms();
        gpu.wait();
        frames.add(timer.ms());
        submit.add(cpu);
        sum += gpu.stats().instances;
        peak = std::max<std::uint64_t>(peak,gpu.stats().instances);
        fallbacks += scene.stream.stats().fallbacks != 0;
    }
    submit.print("record_cpu");
    frames.print("record_and_gpu_wait");
    std::cout << "mean_sprites=" << sum/count << " peak_sprites=" << peak
        << " fallback_frames=" << fallbacks << " page_uploads=" << scene.stream.stats().loaded
        << " over_16.7_ms=" << std::count_if(frames.data.begin(),frames.data.end(),
            [](double elapsed) { return elapsed > 16.7; }) << '\n';
    memory();
}
}
int main(int argc,char** argv) try {
    const bool large=argc>1 && std::string_view(argv[1])=="capture-world";
    const bool basins=argc>1 && std::string_view(argv[1])=="capture-basins";
    const bool local=basins || (argc>1 && std::string_view(argv[1])=="capture-shifts");
    const bool service=argc>1 && std::string_view(argv[1])=="capture-visits";
    const bool marking=argc>1 && std::string_view(argv[1])=="capture-marks";
    const bool metropolis=argc>1 && std::string_view(argv[1])=="capture-city";
    const bool streets=argc>1 && std::string_view(argv[1])=="capture-streets";
    const bool capital=argc>1 && std::string_view(argv[1])=="capture-capital";
    bool still = capital || streets || metropolis || marking || service || local || large || (argc>1 && std::string_view(argv[1])=="capture");
    U32 frames = !still && argc>1 ? number(argv[1],2,30000) : 540;
    U32 density = argc>2 ? number(argv[2],0,500000) : 0;
    U32 width = argc>3 ? number(argv[3],320,7680) : still ? 1280u : 1920u;
    const Viewport size{width,width*9/16};
    d3d11::Renderer gpu({size,Scene::slots});
    std::cout << "adapter=" << gpu.adapter() << std::endl;
    Scene scene(gpu,size,fs::absolute(argv[0]).parent_path()/"coast.atlas",still ? 0u : 3u);
    if (capital) capital_stills(gpu,scene);
    else if (streets) street_stills(gpu,scene);
    else if (metropolis) city_stills(gpu,scene);
    else if (marking) mark_stills(gpu,scene);
    else if (service) visit_stills(gpu,scene);
    else if (local) shift_stills(gpu,scene,basins);
    else if (still) stills(gpu,scene,large);
    else performance(gpu,scene,frames,density,argc>4 ? number(argv[4],0,2) : 0);
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
