#include "check.hpp"
#include "../labs/traffic_frame.hpp"
#include <thread>
#include <numeric>

int main() {
    using namespace lab;
    using namespace std::chrono_literals;
    {
        TrafficRun trial(true,0,true);
        TrafficFrame snapshot;
        constexpr std::array<unsigned,6> changed{0,29208,28515,26212,29892,29689};
        constexpr std::array<unsigned,6> late{9414,9083,113,9377,9148,564};
        for (unsigned day=0;day<changed.size();++day) {
            trial.step();
            trial.publish(snapshot,sample_trip);
            const auto& info=snapshot.choice;
            CHECK(info.round==day+1 && info.changed==changed[day] && info.current<8);
            CHECK(info.preference && info.preference<=8 && snapshot.planned==(day%3!=2));
            CHECK(snapshot.track.target==commute::destination(info.current));
            if (day) CHECK(info.previous<8 && info.duration && info.previous_late==late[day-1]);
            else CHECK(info.previous==unmatched && info.first_choices==26834);
            while (!trial.finished()) trial.step();
            CHECK(trial.city().transport.now()==600 && trial.city().delivered==40'000);
            CHECK(trial.local_stock->received==100'000 && trial.local_stock->late_count==late[day]);
            static_cast<void>(trial.local_stock->audit());
            if (day+1<changed.size()) trial.rotation->roll(trial.local,trial.local_stock);
        }
        TrafficRun ordinary(true,0);
        ordinary.step();
        snapshot.team.slots=123;
        snapshot.regions.population=1'200'000;
        snapshot.generation=100;
        ordinary.publish(snapshot,sample_trip);
        CHECK(!snapshot.team && !snapshot.regions.population && !snapshot.generation);
        CHECK(!snapshot.choice.round && !snapshot.choice.first_choices);
    }
    {
        LiveTraffic server;
        server.speed(0);
        auto local=server.latest();
        THROWS_AS(std::invalid_argument,server.population(32));
        THROWS_AS(std::invalid_argument,server.population(0,true));
        server.population(1'200'000);
        const auto end=Clock::now()+std::chrono::seconds(60);
        for (;;) {
            auto view=server.latest();
            if (view && view->regions.population) {
                const auto& data=view->regions;
                CHECK(data.tick==1 && view->tick==0 && data.population==1'200'000);
                CHECK(data.residents.size()==1200 && data.journeys.size()==regions::batch);
                CHECK(data.in_transit==regions::batch*regions::party_size);
                CHECK(std::accumulate(data.residents.begin(),data.residents.end(),data.in_transit)==
                    data.population);
                CHECK(!local->regions.population);
                break;
            }
            CHECK(Clock::now()<end);
            std::this_thread::sleep_for(1ms);
        }
        CHECK(!server.toggle_adaptive() && !server.adaptive());
        CHECK(!server.cycle_ferry() && !server.service());
        auto normal=server.latest();
        CHECK(!normal->team && !server.workshops());
        server.population(1'200'000,true);
        auto wait_view=[&](auto predicate) {
            while (!predicate(*server.latest())) {
                CHECK(Clock::now()<end);
                std::this_thread::sleep_for(1ms);
            }
        };
        wait_view([](const auto& f){return static_cast<bool>(f.team);});
        auto job=server.latest();
        CHECK(server.workshops() && job->team.time==1 && job->team.slots==300'000 &&
            job->team.id==sample_trip/4 && !job->team.arrived && !job->team.value);
        // Pin both spare slots. The worker must retry the new snapshot on
        // pause, and must not save the wrong generation in the meantime.
        const auto missed=server.skipped();
        server.restart();
        while (server.skipped()==missed) {
            CHECK(Clock::now()<end);
            std::this_thread::sleep_for(1ms);
        }
        CHECK(!server.checkpoint("stale.snapshot",true));
        normal={};
        wait_view([&](const auto& f){return f.generation!=job->generation;});
        CHECK(server.latest()->team==job->team);
        job={};
        server.watch(39'999);
        wait_view([](const auto& f){return f.team.id==9'999;});
        server.population(1'200'000);
        wait_view([](const auto& f){return !f.team;});
        CHECK(!server.workshops() && server.latest()->regions.tick==1);
        server.population(0);
        while (server.latest()->regions.population) {
            CHECK(Clock::now()<end);
            std::this_thread::sleep_for(1ms);
        }
        CHECK(!local->regions.population && server.population()==0);
    }
    for (unsigned mode:{1u,2u}) {
        TrafficRun trial(true,0,false,mode);
        TrafficFrame view;
        for (unsigned tick=0;tick<=210;++tick) trial.step();
        trial.publish(view,ferry_trip);
        CHECK(view.ferry.mode==mode && view.ferry.next==220 && view.ferry.count==2);
        CHECK(view.ferry.waiting>4000 && view.ferry.aboard==600);
        CHECK(view.track.queue && view.track.queue->link==4 && view.track.queue->entry==368);
        CHECK(view.track.queue->ahead==(mode==1?4790u:4531u));
        while (trial.city().transport.now()<=368) trial.step();
        trial.publish(view,ferry_trip);
        CHECK(!view.track.queue && view.track.crossed==4);
        CHECK(std::any_of(view.ferry.sailing.begin(),view.ferry.sailing.end(),[](auto boat) {
            return boat.id==ferry_trip && boat.count && boat.start==368;
        }));
        while (!trial.finished()) trial.step();
        CHECK(trial.local_stock->late_count==(mode==1?16465u:18000u));
        static_cast<void>(trial.local_stock->audit());
    }
    {
        TrafficRun trial(true,0,true,2);
        for (unsigned day=0;day<2;++day) {
            CHECK(trial.city().transport.timetable().routing==ServiceRouting::earliest);
            while (!trial.finished()) trial.step();
            CHECK(trial.local_stock->received==100'000);
            if (!day) trial.roll();
        }
    }
    for (unsigned i=0;i<12;++i) {
        LiveTraffic server;
        auto opening=server.latest();
        CHECK(opening && opening->sent>=200 && opening->planned);
        const auto sent=opening->sent;
        server.speed(0);
        server.watch(i);
        server.toggle_closure();
        auto end=Clock::now()+std::chrono::seconds(5);
        bool restarted=false;
        while (Clock::now()<end) {
            auto read=server.latest();
            CHECK(read);
            if (!read->planned && read->track.id==i) {
                CHECK(read->tick==0 && read->sent==200 && read->agents.size()==200);
                restarted=true;
                break;
            }
            std::this_thread::sleep_for(1ms);
        }
        CHECK(restarted && opening->sent==sent && opening->planned);
        THROWS_AS(std::out_of_range,server.watch(Crossing::requests));
    }
}
