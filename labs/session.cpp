#include "traffic_frame.hpp"
#include "comparison.hpp"
#include <thread>

namespace {
using namespace lab;
using namespace std::chrono_literals;
struct Scratch {
    fs::path folder,file;
    Scratch() {
        folder=fs::current_path()/("meridian-session-"+
            std::to_string(Clock::now().time_since_epoch().count()));
        file=folder/"roundtrip.bin";
        require(fs::create_directory(folder),"no private session directory");
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove(file,ec); fs::remove(folder,ec);
    }
};
template<class Predicate>
void await(LiveTraffic& server,Predicate ready) {
    const auto end=Clock::now()+120s;
    for (;;) {
        auto view=server.latest();
        if (view && ready(*view)) return;
        require(Clock::now()<end,"live checkpoint timeout");
        std::this_thread::sleep_for(1ms);
    }
}
FileState finish(LiveTraffic& server) {
    await(server,[&](auto&) { return !server.file_state().busy(); });
    return server.file_state();
}
}
int main(int argc,char** argv) try {
    const auto rows=argc>1?number(argv[1],600'000,30'000'000):1'200'000;
    const bool planned=argc<=2 || number(argv[2],0,1);
    const bool late_error=argc<=3 || number(argv[3],0,1);
    const bool work=argc>4 && number(argv[4],0,1);
    const bool local=argc>5 && number(argv[5],0,1);
    const bool basins=argc>6 && number(argv[6],0,1);
    const bool expanded=argc>7 && number(argv[7],0,1);
    const auto target=argc>8?number(argv[8],110,5600):110u;
    require(argc<=9,"unknown session arguments");
    Scratch scratch;
    LiveTraffic server;
    require(!server.checkpoint(scratch.file,false),"local checkpoint should be rejected");
    server.speed(0);
    if (!planned) server.toggle_closure();
    server.population(rows,work,local,basins,expanded);
    await(server,[&](const TrafficFrame& view) {
        return view.regions.population==rows && view.planned==planned && static_cast<bool>(view.team)==work && static_cast<bool>(view.local)==local &&
               static_cast<bool>(view.local.offsets)==basins && static_cast<bool>(view.capital)==expanded;
    });
    server.speed(8);
    await(server,[&](auto& f){return f.regions.tick>=target;});
    Stopwatch saving;
    require(server.checkpoint(scratch.file,false),"submit save failed");
    require(!server.checkpoint(scratch.file,true),"concurrent load accepted");
    const auto saved=finish(server);
    const auto save_ms=saving.ms();
    require(saved.stage==FileStage::saved && saved.tick>=target,"save did not finish");
    require(saved.written==fs::file_size(scratch.file),"missing final progress");
    {
        std::ifstream bytes(scratch.file,std::ios::binary);
        ArchiveReader header(bytes);
        require(header.compact(),"host must save in compact mode");
        bool rejected=false;
        try {
            if (expanded) static_cast<void>(SessionData::read(header,rows,work,local,basins,false));
            else static_cast<void>(SessionData::read(header,rows,local?work:!work,local,local && !basins));
        }
        catch (const std::runtime_error&) { rejected=true; }
        require(rejected,"different session profile accepted");
    }
    const auto advanced=server.latest()->regions.tick;
    std::cout<<"live_session rows="<<rows<<" closed="<<planned<<" save_tick="<<saved.tick
             <<" workshops="<<work<<" local="<<local<<" basins="<<basins<<" wrong_profile_rejected=1 compact=1 seen_ms="<<save_ms<<" continued_to="<<advanced<<" bytes="<<fs::file_size(scratch.file)
             <<std::endl;
    await(server,[&](auto& f){return f.regions.tick>saved.tick+8;});
    server.speed(0);
    // The detailed crossing compares the *same* first-day phase. Observe
    // the acknowledged pause first, so a last in-flight step cannot race
    // the replay command. Other profiles start the new run at step one.
    await(server,[&](auto& f){return f.speed==0;});
    const auto before_switch=server.latest()->regions.tick;
    const auto replay_tick=expanded?(before_switch-1)%Crossing::cycle+1:1;
    server.toggle_closure();
    await(server,[&](auto& f){return f.planned!=planned;});
    auto old=server.latest();
    require(old->regions.tick==replay_tick,"wrong replay phase");
    Stopwatch loading;
    require(server.checkpoint(scratch.file,true),"submit read failed");
    const auto loaded=finish(server);
    require(loaded.stage==FileStage::loaded && loaded.tick==saved.tick,"load did not finish");
    await(server,[&](auto& f){return f.planned==planned && f.regions.tick==saved.tick;});
    const auto load_ms=loading.ms();
    auto restored=server.latest();
    require(old->regions.tick==replay_tick && old->planned!=planned,"older frame changed");
    const bool expected_closed=planned && (!expanded || saved.tick<=Crossing::reopen_at);
    require(restored->regions.population==rows && restored->closed==expected_closed &&
        restored->tick+1==saved.tick && static_cast<bool>(restored->team)==work,"wrong visible frame");
    if (expanded) {
        auto& f=*restored->capital;
        require(f.tick==saved.tick && f.residents()==Crossing::requests &&
            f.leg==static_cast<U32>(saved.tick>Crossing::return_at) && f.sent==f.active.size()+f.arrived &&
            f.team.id==sample_trip/4 && f.team.arrived==restored->team.arrived &&
            f.team.finish==restored->team.finish && f.disruption==planned &&
            (!f.leg || (!f.team.ticket && f.team.finish && f.team.arrived==4)),
            "wrong capital frame");
        std::cout<<"capital_riders="<<f.residents()<<" leg="<<f.leg<<" active_streets="<<f.active.size()
                 <<" street_arrivals="<<f.arrived<<" street_sent="<<f.sent<<" street_team="<<f.team.id
                 <<" street_loaded=1\n";
    }
    if (work) {
        const auto& job=restored->team;
        require(job.time==saved.tick && job.slots==rows/4 && job.id==sample_trip/4,
            "bad team after restore");
        std::cout<<"team="<<job.id<<" arrivals="<<job.arrived<<" amount="<<job.value
                 <<" target="<<job.target<<" forecast="<<job.forecast<<" due="<<job.due<<'\n';
    }
    std::cout<<"restored_tick="<<loaded.tick<<" load_seen_ms="<<load_ms
             <<" active="<<restored->counts.total()<<" in_transit="<<restored->regions.in_transit
             <<" before_switch="<<before_switch<<" replay_tick="<<replay_tick
             <<" old_frame_retained=1\n";
    if (local) {
        const auto& frame=restored->local;
        require(static_cast<bool>(frame.offsets)==basins && frame.tick==saved.tick && frame.agents==U64{rows}*40/100-160'000 &&
            frame.totals.sent==frame.active.total()+frame.totals.arrived,"bad local frame");
        std::cout<<"rural_workers="<<frame.agents<<" rural_traffic="<<frame.active.total()
                 <<" rural_arrivals="<<frame.totals.arrived<<" busy_towns="<<frame.busy.size()<<'\n';
        const auto other=frame.focus.district==4u?5u:4u;
        server.observe_place(other);
        await(server,[&](auto& v) {return v.local.focus.district==other;});
        auto area=server.latest();
        require(area->local.tick==saved.tick && area->local.totals==frame.totals &&
            area->local.busy==frame.busy,"observation moved local time");
    }
    // Release pins before resuming simulation.
    old={}; restored={};
    if (late_error) {
        { std::ofstream damaged(scratch.file,std::ios::binary|std::ios::app);
          damaged.put('x'); require(damaged.good(),"cannot inject trailing byte"); }
        auto before=server.latest();
        require(server.checkpoint(scratch.file,true),"submit damaged read");
        require(finish(server).stage==FileStage::load_error,"bad footer accepted");
        auto after=server.latest();
        require(before.sequence()==after.sequence() && before->digest==after->digest && before->team==after->team &&
            before->regions.residents==after->regions.residents,"active state replaced");
        std::cout<<"trailing_byte_rejected=1 active_frame_unchanged=1\n";
    }
    server.speed(8);
    await(server,[&](auto& f){return f.regions.tick>saved.tick+16;});
    std::cout<<"resumed_tick="<<server.latest()->regions.tick<<" result=PASS\n";
    memory();
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
