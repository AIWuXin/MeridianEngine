#include "check.hpp"
#include <meridian/cow_block.hpp>
#include <array>
#include <barrier>
#include <cstdint>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace meridian;
namespace {
struct Value {
    unsigned n;
    bool fail=false;
    explicit Value(unsigned value):n(value){}
    Value(const Value& other):n(other.n) {
        if (other.fail) throw std::runtime_error("injected copy failure");
    }
    Value(Value&)=delete;
};
void lifetime() {
    CowBlock<Value> a(std::in_place,17u);
    a.edit().fail=true;
    auto b=a;
    CHECK(&a.read()==&b.read());
    THROWS_AS(std::runtime_error,b.edit());
    CHECK(a.read().n==17 && b.read().n==17 && &a.read()==&b.read());
    b=CowBlock<Value>(std::in_place,15u);
    const auto* unique=&a.read();
    a.edit().fail=false;
    CHECK(&a.read()==unique);
    b=a;
    b.edit().n=1;
    CHECK(&a.read()!=&b.read() && a.read().n==17 && b.read().n==1);
    auto c=std::move(b);
    CHECK(!b && c && c.read().n==1);
    b=c;
    CHECK(&b.read()==&c.read());
    CowBlock<std::array<int,4>> initial;
    for (int n:initial.read()) CHECK(!n);
}
void simultaneous() {
    using Block=CowBlock<std::vector<unsigned>>;
    constexpr unsigned rounds=4000,lanes=4;
    Block master(std::in_place,64u,0u);
    std::array<Block,lanes> views;
    std::barrier<> barrier(lanes+1);
    std::array<std::jthread,lanes> threads;
    for (unsigned i=0;i<lanes;++i) {
        threads[i]=std::jthread([&,i] {
            for (unsigned t=0;t<rounds;++t) {
                barrier.arrive_and_wait();
                Block local=std::move(views[i]);
                barrier.arrive_and_wait();
                for (auto n:local.read()) CHECK(n==t);
                // Alternate between readers releasing the final other
                // reference, and multiple independent writers detaching.
                if (t%2 && i%2) {
                    local.edit().front()=rounds+i;
                    CHECK(local.read().back()==t);
                }
            }
        });
    }
    for (unsigned t=0;t<rounds;++t) {
        for (auto& v:views) v=master;
        barrier.arrive_and_wait();
        barrier.arrive_and_wait();
        for (auto& n:master.edit()) ++n;
    }
    for (auto& job:threads) job.join();
    for (auto n:master.read()) CHECK(n==rounds);
}
}
int main() {
    lifetime();
    simultaneous();
}
