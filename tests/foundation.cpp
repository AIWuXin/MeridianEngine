#include "check.hpp"
#include <meridian/calendar.hpp>
#include <meridian/executor.hpp>
#include <meridian/table.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <random>
#include <stdexcept>
#include <vector>
#include <thread>
#include <latch>

using namespace meridian;

void table_test() {
    Table<std::uint64_t, std::uint32_t, std::uint32_t> t;
    CHECK(!t.contains({}));
    t.reserve(32);
    CHECK(t.append(6) == 0);
    const auto old = t.handle_at(2);
    t.column<0>()[2] = UINT64_MAX;
    CHECK(Handle::from_value(old.value()) == old);
    CHECK(t.erase(old));
    CHECK(!t.contains(old));
    CHECK(!t.erase(old));
    CHECK(t.handle_at(2) == Handle{});
    CHECK(t.erase(t.handle_at(3)));
    CHECK(t.size() == 4 && t.extent() == 6);
    const auto valid = t.image();
    auto bad = valid;
    bad.free[1] = bad.free[0];
    CHECK(!t.restore(std::move(bad)));
    bad = valid;
    bad.free.pop_back();
    CHECK(!t.restore(std::move(bad)));
    bad = valid;
    std::get<1>(bad.columns).clear();
    CHECK(!t.restore(std::move(bad)));
    CHECK(t.create().slot == 3);
    auto fresh = t.create();
    CHECK(fresh.slot == 2 && !t.contains(old) && t.contains(fresh));
    CHECK(t.column<0>()[2] == 0);
    auto retired = t.image();
    retired.generations[2] = UINT32_MAX;
    CHECK(t.restore(std::move(retired)));
    CHECK(t.erase(t.handle_at(2)));
    CHECK(t.create().slot == 6);
    CHECK(t.size() == 6 && t.extent() == 7);
    THROWS_AS(std::length_error, t.append(UINT32_MAX));
}

void calendar_test() {
    Calendar queue(3, 4);
    const Event a{7, 1, 1, 1, 7};
    CHECK(queue.push(a));
    CHECK(!queue.push(std::array{a, Event{1, 2, 3, 4, 5}}));
    CHECK(queue.size() == 1 && queue.next_deadline() == 7);
    CHECK(!queue.skip_to(8));
    CHECK(queue.skip_to(4));
    auto b = a;
    b.payload = 2;
    CHECK(queue.push(b));
    CHECK(queue.skip_to(7));
    std::vector<Event> out{a};
    CHECK(!queue.pop(out));
    CHECK(out.empty() && queue.now() == 7);
    THROWS_AS(std::logic_error, queue.snapshot());
    CHECK(queue.cancel(b) == 2);
    CHECK(queue.push(a));
    CHECK(!queue.restore(0, std::array{a, b}));
    CHECK(queue.pop(out) && out.size() == 1 && out.front().payload == 7);
    CHECK(!queue.push(a));
    CHECK(queue.push({UINT64_MAX - 1, 0, 0, 0, 1}));
    CHECK(queue.skip_to(UINT64_MAX - 1));
    CHECK(queue.pop(out) && out.size() == 1);
    THROWS_AS(std::overflow_error, queue.pop(out));

    // Differential test against a canonical per-deadline map. Use a tiny,
    // non-power-of-two wheel to force frequent wraps and promotions.
    std::mt19937 source(42);
    auto gen=[&]{return static_cast<std::uint32_t>(source());};
    std::map<Tick, std::vector<Event>> reference;
    Calendar q(0, 7);
    std::uint32_t serial = 0;
    for (Tick now = 0; now < 5000; ++now) {
        for (int j = 0; j < 7; ++j) {
            Event e{now + gen() % 51, gen() % 3, gen() % 13, ++serial, gen()};
            CHECK(q.push(e));
            if (gen() % 4 == 0) CHECK(q.cancel(e) == 1);
            else reference[e.tick].push_back(e);
        }
        if (now % 41 == 0) {
            auto image = q.snapshot();
            std::reverse(image.begin(), image.end());
            CHECK(q.restore(now, image));
        }
        CHECK(q.now() == now && q.next_deadline() == reference.begin()->first);
        CHECK(q.pop(out));
        auto& expected = reference[now];
        CHECK(order_events(expected));
        CHECK(out.size() == expected.size());
        for (std::size_t i = 0; i < out.size(); ++i)
            CHECK(out[i].sequence == expected[i].sequence);
        reference.erase(now);
    }
}

void time_test() {
    using namespace std::chrono_literals;
    constexpr DrawSeries fixed(7, 27, 93);
    static_assert(fixed(42) == draw(7, 27, 93, 42));
    constexpr std::array<std::uint64_t, 6> keys{0, 1, UINT32_MAX, 1ULL << 63, UINT64_MAX - 1, UINT64_MAX};
    for (auto seed : keys) for (auto id : keys) for (auto stream : keys) {
        const DrawSeries series(seed, id, stream);
        for (auto at : keys) {
            CHECK(series(at) == draw(seed, id, stream, at));
            CHECK(series(~at) == draw(seed, id, stream, ~at));
            CHECK(series(at) == draw(seed, id, stream, at));
        }
    }
    FixedClock clock(10);
    clock.accrue(1250ms, 8);
    CHECK(clock.due() == 100);
    clock.consume(4);
    clock.accrue(500ms, 0);
    CHECK(clock.due() == 96);
    clock.accrue(50ms);
    CHECK(clock.interpolation() == .5);
    THROWS_AS(std::out_of_range, clock.consume(97));
    THROWS_AS(std::invalid_argument, clock.accrue(-1ns));
    THROWS_AS(std::overflow_error, clock.accrue(std::chrono::nanoseconds::max(), 8));
    CHECK(clock.due() == 96);
    for (auto n : {0u, 1u, 4u, 30'000'000u, UINT32_MAX}) {
        std::uint32_t total = 0;
        for (unsigned i = 0; i < 6000; ++i) {
            auto slice = periodic_slice(n, i, 6000);
            CHECK(slice.begin == total && slice.end >= slice.begin);
            total = slice.end;
        }
        CHECK(total == n);
    }
}

void barrier_stress() {
    Executor pool(8);
    std::array<std::atomic<unsigned>,31> calls{};
    // Many short phases may finish on the dispatcher before a worker wakes.
    // Deliberately mix arbitrary grains, exceptions and one-block calls.
    for (unsigned epoch=0;epoch<4096;++epoch) {
        const auto count=1+epoch%31, grain=1+(epoch*13)%7;
        const auto blocks=1+(count-1)/grain;
        const bool throwing=(epoch%23)==0;
        const auto bad=blocks/2;
        for (auto& call:calls) call=0;
        bool failed=false;
        try {
            pool.run(count,grain,[&,epoch](unsigned block,Range part) {
                if ((epoch+block)%19==0) std::this_thread::yield();
                for (auto i=part.begin;i<part.end;++i) ++calls.at(i);
                if (throwing && block>=bad) throw block;
            });
        } catch (unsigned block) {
            CHECK(throwing && block==bad);
            failed=true;
        }
        CHECK(failed==throwing);
        for (unsigned i=0;i<calls.size();++i) CHECK(calls[i]==(i<count?1u:0u));
    }
    std::latch active{1},resume{1};
    std::thread dispatch([&] {
        pool.run(2,1,[&](unsigned block,Range) {
            if (!block) { active.count_down(); resume.wait(); }
        });
    });
    active.wait();
    THROWS_AS(std::logic_error,pool.run(2,1,[](unsigned,Range) {}));
    resume.count_down();
    dispatch.join();
}

void parallel_test() {
    THROWS_AS(std::invalid_argument, Executor(0));
    for (auto lanes : {1u, 2u, 4u, 8u}) {
        Executor e(lanes);
        std::vector<std::uint64_t> values(10003);
        for (unsigned epoch = 1; epoch < 40; ++epoch) {
            const auto grain = epoch * 5;
            e.run(static_cast<unsigned>(values.size()), grain,
                [&](unsigned block, Range r) {
                    CHECK(r.begin == block * grain);
                    for (auto i = r.begin; i < r.end; ++i)
                        values[i] = draw(42, i, 27, epoch);
                });
            for (unsigned i = 0; i < values.size(); ++i)
                CHECK(values[i] == draw(42, i, 27, epoch));
        }
        std::atomic<int> completed = 0;
        try {
            e.run(101, 1, [&](unsigned b, Range) {
                ++completed;
                if (b == 89 || b == 4 || b == 1) throw b;
            });
            CHECK(false);
        } catch (unsigned b) { CHECK(b == 1); }
        CHECK(completed == 101);
        e.run(1, 1, [&](unsigned, Range) {
            THROWS_AS(std::logic_error, e.run(2, 1, [](unsigned, Range) {}));
        });
        e.run(5, 1, [&](unsigned, Range) { ++completed; });
        CHECK(completed == 106);
    }
}

int main() {
    table_test();
    time_test();
    calendar_test();
    parallel_test();
    barrier_stress();
}
