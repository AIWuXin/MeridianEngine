#include "check.hpp"
#include <meridian/stream.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <thread>

using namespace meridian::planet;

void exercise(unsigned workers,bool progressive=false) {
    constexpr std::size_t count = 512;
    std::array<std::uint64_t,count> storage{};
    std::atomic<bool> fail_once = true;
    TileBudget budget;
    budget.max_level = 4;
    budget.max_pending = 16;
    budget.slots = count;
    budget.buffered_prefetch=true;
    budget.progressive=progressive;
    budget.blend_px=.24;
    TileStream stream(budget,8,workers,[&](Cell cell, std::span<std::uint8_t> data) {
        if (cell.level && fail_once.exchange(false)) throw std::runtime_error("decode");
        auto id = cell.key();
        std::memcpy(data.data(),&id,sizeof(id));
    },progressive?8*65+7:0);
    Camera camera(6'371'000,{576,324});
    const auto owner = std::this_thread::get_id();
    auto upload = [&](unsigned slot, std::span<const std::uint8_t> data) {
        CHECK(std::this_thread::get_id() == owner);
        std::memcpy(&storage.at(slot),data.data(),data.size());
    };
    THROWS_AS(std::logic_error, stream.update(camera,3,1,upload));
    stream.roots(upload);
    bool decode_failed = false, upload_failed = false;
    const auto until = std::chrono::steady_clock::now()+std::chrono::seconds(8);
    unsigned complete = 0;
    while (std::chrono::steady_clock::now() < until && complete < 3) {
        const auto loaded = stream.stats().loaded;
        try {
            const auto& view = stream.update(camera,7,3,[&](auto slot,auto data) {
                if (decode_failed && !upload_failed) {
                    upload_failed = true;
                    throw std::domain_error("upload");
                }
                upload(slot,data);
            });
            CHECK(!view.empty() && view.data()==stream.visible().data() &&
                  view.size()==stream.visible().size());
            for (const auto& ref : view) {
                CHECK(storage.at(ref.slot) == ref.source().key());
                if (ref.parent_weight) CHECK(storage.at(ref.parent_slot)==ref.cell.parent().key());
            }
            CHECK(stream.stats().loaded-loaded <= 3);
            CHECK(stream.backlog() <= budget.max_pending+workers);
            if (!stream.stats().fallbacks && !stream.backlog()) ++complete;
        } catch (const std::domain_error&) {
            CHECK(upload_failed);
        } catch (const std::runtime_error&) {
            CHECK(!decode_failed);
            decode_failed = true;
        }
        std::this_thread::yield();
    }
    CHECK(decode_failed && upload_failed && complete == 3);
    for (int i = 0; i < 150; ++i) {
        camera.orbit({0,1,0},.2);
        if (i % 5 == 0) stream.invalidate(Cell::locate(camera.frame().center(),3));
        if (i%7==1) {
            auto cell=Cell::locate(camera.frame().center(),8);
            stream.invalidate(TileChanges(cell.children()));
        }
        Camera forecast=camera;
        forecast.orbit({0,1,0},.8);
        Camera far=forecast;
        far.orbit({.2,.4,.5},.73);
        auto view = i%3?stream.update_path(camera,8,2,upload,std::array{forecast,forecast,far})
                       :stream.update(camera,8,2,upload,&forecast);
        CHECK(stream.stats().pending<=budget.max_pending &&
              stream.stats().resident<=budget.slots);
        CHECK(!view.empty());
        for (const auto& ref : view) {
            CHECK(storage.at(ref.slot) == ref.source().key());
            if (ref.parent_weight) CHECK(storage.at(ref.parent_slot)==ref.cell.parent().key());
        }
    }
}

void residency(unsigned workers,bool progressive) {
    TileBudget budget;
    budget.slots=10;
    budget.max_pending=2;
    budget.max_level=1;
    budget.progressive=progressive;
    Camera view(6'371'000,{1920,1080});
    view.set_zoom(0.);
    std::atomic<unsigned> generation=0,calls=0;
    std::array<std::uint64_t,10> storage{};
    auto decode=[&](Cell cell,std::span<std::uint8_t> data) {
        if (cell.level) ++calls;
        auto bits=cell.key()^(static_cast<std::uint64_t>(generation.load())<<48);
        std::memcpy(data.data(),&bits,8);
    };
    auto upload=[&](unsigned slot,std::span<const std::uint8_t> bytes) {
        std::memcpy(&storage.at(slot),bytes.data(),8);
    };
    TileStream stream(budget,8,workers,decode,8*8+7);
    THROWS_AS(std::logic_error,stream.prime(view,upload));
    stream.roots(upload);
    auto face=[&](double z) {
        view.focus(Frame({0,0,z}));
        CHECK(stream.prime(view,upload));
        CHECK(stream.visible().size()==4 && !stream.stats().fallbacks);
        for (auto ref:stream.visible()) {
            CHECK(ref.cell.level==1 && !ref.inherited && !ref.stale);
            const auto revision=z>0?generation.load():0;
            CHECK(storage.at(ref.slot)==(ref.cell.key()^(std::uint64_t{revision}<<48)));
        }
        const auto cache=stream.cache_stats();
        CHECK(cache.capacity==8 && cache.pages<=8 && cache.bytes==cache.pages*8);
    };
    face(1.);
    face(-1.);
    CHECK(calls==8 && stream.cache_stats().misses==8 && stream.cache_stats().pages==8);
    face(1.);
    CHECK(calls==8 && stream.cache_stats().hits==4);
    face(-1.);
    generation=1;
    const Cell region{Face::pz,0,0,0};
    stream.invalidate(region);
    CHECK(stream.cache_stats().invalidated==4 && stream.cache_stats().pages==4);
    face(1.);
    CHECK(calls==12);
    generation=2;
    stream.invalidate(TileChanges(region.children()));
    CHECK(stream.cache_stats().invalidated==8);
    face(1.);
    CHECK(calls==16);
    // A failed upload from a RAM hit is consumed. No stale page may be
    // published and the next prime must make progress on a new ticket.
    generation=0;
    stream.invalidate(region);
    face(1.);
    view.focus(Frame({0,0,-1}));
    THROWS_AS(std::domain_error,stream.prime(view,[](auto,auto){throw std::domain_error("upload");}));
    face(-1.);
    CHECK(stream.cache_stats().misses>20);
    budget.slots=6;
    TileStream minimal(budget,8,workers,decode,7);
    minimal.roots(upload);
    CHECK(!minimal.prime(view,upload) && !minimal.visible().empty());
    CHECK(!minimal.cache_stats().capacity && !minimal.cache_stats().bytes);
    budget.slots=10;
    TileStream tiny(budget,8,workers,decode,9);
    tiny.roots(upload);
    CHECK(tiny.prime(view,upload));
    CHECK(tiny.cache_stats().pages==1 && tiny.cache_stats().replaced==3);
}

void inflight() {
    TileBudget budget;
    budget.slots=10;
    budget.max_pending=2;
    budget.max_level=1;
    Camera view(6'371'000,{1920,1080});
    std::atomic<bool> started{},resume{};
    std::atomic<unsigned> revision{};
    std::array<std::uint8_t,10> storage{};
    TileStream stream(budget,1,1,[&](Cell c,std::span<std::uint8_t> bytes) {
        bytes.front()=static_cast<std::uint8_t>(revision.load());
        if (c.level && !started.exchange(true)) {
            started.notify_all();
            resume.wait(false);
        }
    },20);
    auto upload=[&](unsigned slot,std::span<const std::uint8_t> bytes) {
        storage.at(slot)=bytes.front();
    };
    stream.roots(upload);
    stream.update(view,2,0,upload);
    started.wait(false);
    revision=1;
    stream.invalidate(Cell{Face::pz,0,0,0});
    resume=true;
    resume.notify_all();
    CHECK(stream.prime(view,upload));
    for (auto ref:stream.visible()) CHECK(storage.at(ref.slot)==1);
    view.focus(Frame({0,0,-1}));
    CHECK(stream.prime(view,upload));
    view.focus(Frame({0,0,1}));
    CHECK(stream.prime(view,upload));
    CHECK(stream.cache_stats().hits==4);
    for (auto ref:stream.visible()) CHECK(storage.at(ref.slot)==1);
}

int main() {
    inflight();
    for (auto count:{0u,1u,4u}) {
        exercise(count);
        exercise(count,true);
        residency(count,false);
        residency(count,true);
    }
}
