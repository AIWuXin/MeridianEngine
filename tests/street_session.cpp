#include "check.hpp"
#include "../labs/street_session.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace {
using namespace lab::city;
using namespace std::chrono_literals;
using lab::Clock;
void sample() {
    District city0;
    Streets roads(city0.view,Streets::Width::narrow);
    StreetDay a(roads,2000),b(roads,2000);
    StreetCapture capture(a);
    StreetFrame f;
    auto advance=[&](StreetDay& day,U32 target) {
        while (day.now()<target) day.step();
    };
    capture.copy(a,f);
    CHECK(f.active.empty() && f.tick==0 && !f.at_job(0));
    for (auto tick:{183u,361u,731u,1301u,3000u,3311u,6000u}) {
        advance(a,tick);
        capture.copy(a,f,42);
        CHECK(f.tick==tick && f.residents()==2000 && f.closed==(tick>360 && tick<=1300));
        CHECK(f.sent==f.arrived+f.active.size());
        CHECK(f.watched==a.outcome(42,f.leg));
        CHECK(f.active.empty()==(f.next(UINT32_MAX)==UINT32_MAX));
        U32 n=0;
        for (auto& trip:f.active) {
            auto id=trip.id;
            auto* j=a.transit.find(id);
            CHECK(j && (j->stage==Stage::queued)==trip.queued());
            auto p=f.where(id,0),q=f.where(id,1);
            auto distance=std::abs(q.x-p.x)+std::abs(q.y-p.y);
            CHECK(distance<=1 && (trip.queued()==(distance==0)));
            if (j->stage==Stage::moving) {
                auto elapsed=tick-1-j->entered;
                const auto& path=roads.graph().trace(j->link);
                auto index0=std::find_if(path.begin(),path.end(),[&](auto& w){return elapsed<w.end;});
                CHECK(index0!=path.end());
                auto start=location(index0->from),to=location(index0->to);
                auto actual=start+(to-start)*(double(elapsed-index0->begin)/(index0->end-index0->begin));
                CHECK(actual.x==p.x && actual.y==p.y);
            } else ++n;
        }
        CHECK(n==f.count.queued);
        if (tick==3000 || tick==6000) CHECK(f.at_job(42)==(tick==3000));
        if (tick==731) {
            const auto bytes=a.save();
            b.load(bytes);
            CHECK(bytes==b.save() && a.stats==b.stats && b.transit.snapshot()==a.transit.snapshot());
            const auto reject=[&](const std::string& corrupt) {
                THROWS_AS(std::exception,b.load(corrupt));
                CHECK(bytes==b.save());
            };
            reject(bytes+"x");
            reject(bytes.substr(0,bytes.size()-1));
            auto damaged=bytes;
            damaged[damaged.size()/2]^=1;
            reject(damaged);
            // Archives with intact checksums can still violate this lab's
            // fixed travel times or claim a zero-hop visit across the city.
            const auto current=a.transit.snapshot();
            auto forged=current;
            auto moving=std::find_if(forged.journeys.begin(),forged.journeys.end(),
                [](const Journey& j){return j.stage==Stage::moving;});
            CHECK(moving!=forged.journeys.end());
            ++moving->due;
            CHECK(a.transit.restore(std::move(forged)));
            reject(a.save());
            CHECK(a.transit.restore(current));
            auto complete=std::find_if(a.results.begin(),a.results.end(),
                [](const Outcome& o){return o.finish!=UINT32_MAX && o.hops>0;});
            CHECK(complete!=a.results.end());
            auto original=*complete;
            complete->hops=0;
            reject(a.save());
            *complete=original;
            CHECK(a.save()==bytes);
        }
        if (tick>=731u) {
            advance(b,tick);
            CHECK(a.digest()==b.digest() && a.stats==b.stats);
        }
    }
    CHECK(a.complete() && b.complete());
}

void session() {
    auto temp=std::filesystem::temp_directory_path()/("meridian-street-"+
        std::to_string(Clock::now().time_since_epoch().count())+".bin");
    CHECK(!std::filesystem::exists(temp));
    District city0;
    {
        StreetSession app(city0.view,temp,0);
        auto wait=[&] {
            auto until=Clock::now()+60s;
            while (app.status().busy!=StreetJob::none) {
                CHECK(Clock::now()<until);
                std::this_thread::sleep_for(1ms);
            }
            return app.status();
        };
        CHECK(!wait().failed && app.latest()->tick==0);
        CHECK(!app.request(StreetJob::none) && !app.request(StreetJob::seek,6001));
        auto old=app.latest();
        CHECK(app.request(StreetJob::seek,64));
        CHECK(wait().boundary==64 && app.latest()->tick==64 && old->tick==0);
        CHECK(app.request(StreetJob::save) && !wait().failed && std::filesystem::exists(temp));
        auto frame=app.latest();
        CHECK(!frame->active.empty());
        const auto tracked=frame->active.front().id;
        CHECK(frame->disruption && frame->find(tracked));
        old={};
        CHECK(app.request(StreetJob::compare));
        CHECK(!wait().failed && !app.latest()->disruption);
        app.watch(tracked);
        CHECK(app.request(StreetJob::load));
        CHECK(!wait().failed);
        auto copy=app.latest();
        CHECK(copy->disruption && copy->tick==64 && copy->watch==tracked &&
            copy->active.size()==frame->active.size());
        CHECK(copy->where(tracked,0).x==frame->where(tracked,0).x);
        frame={};
        copy={};
        {
            std::ofstream short_file(temp,std::ios::binary|std::ios::trunc);
            short_file<<"damaged";
        }
        CHECK(app.request(StreetJob::load) && wait().failed);
        CHECK(app.latest()->tick==64 && app.status().revision>=6);
        CHECK(app.request(StreetJob::seek,0) && wait().boundary==0);
        CHECK(app.request(StreetJob::step) && wait().boundary==1 && app.latest()->tick==1);
        app.speed(8);
        auto end=Clock::now()+10s;
        while (app.latest()->tick<3) {
            CHECK(Clock::now()<end);
            std::this_thread::sleep_for(1ms);
        }
        app.speed(0);
        while (app.latest()->speed) {
            CHECK(Clock::now()<end);
            std::this_thread::sleep_for(1ms);
        }
        const auto paused=app.latest();
        CHECK(paused->interpolation(Clock::now()+2s)==paused->phase);
    }
    CHECK(std::filesystem::remove(temp));
}
} // namespace
int main() {sample();session();}
