#include "check.hpp"
#include <meridian/publication.hpp>
#include <atomic>
#include <stdexcept>
#include <thread>
#include <vector>
using namespace meridian;

int main() {
    Publication<unsigned>::Read saved;
    {
        Publication<unsigned> ring;
        CHECK(!ring.latest());
        CHECK(ring.publish([](unsigned& target){target=7;}));
        saved = ring.latest();
        CHECK(ring.publish([](unsigned& target){target=9;}));
        auto old = ring.latest();
        CHECK(ring.publish([](unsigned& target){target=11;}));
        CHECK(!ring.publish([](unsigned&){CHECK(false);}));
        CHECK(*saved==7 && *old==9 && *ring.latest()==11 && ring.skipped()==1);
        old = {};
        THROWS_AS(std::domain_error,ring.publish([](unsigned& target){
            target = 12;
            throw std::domain_error("incomplete snapshot");
        }));
        CHECK(*ring.latest()==11);
        CHECK(ring.publish([&](unsigned& target){
            THROWS_AS(std::logic_error,ring.publish([](auto&){}));
            target=77;
        }));
        CHECK(ring.latest().sequence()==4);
    }
    CHECK(saved && *saved==7);
    struct Data { unsigned version; std::array<unsigned,128> values; };
    Publication<Data,5> ring;
    std::atomic<unsigned> ready = 0;
    std::atomic<bool> finished = false;
    std::vector<std::thread> readers;
    for (int i=0; i<3; ++i) readers.emplace_back([&] {
        ++ready;
        unsigned seen = 0;
        do {
            auto read = ring.latest();
            if (!read) continue;
            CHECK(read->version>=seen && read.sequence()==read->version);
            seen = read->version;
            for (auto n : read->values) CHECK(n==seen);
        } while (!finished.load());
        CHECK(ring.latest()->version==20000);
    });
    while (ready.load()!=3) std::this_thread::yield();
    for (unsigned n=1;n<=20000;++n) {
        CHECK(ring.publish([&](Data& data) {
            data.version=n;
            data.values.fill(n);
        }));
    }
    finished.store(true);
    for (auto& thread : readers) thread.join();
}
