#include "check.hpp"
#include <meridian/block_store.hpp>
#include <meridian/executor.hpp>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace meridian;
using U32=std::uint32_t;
struct Label {
    std::string name;
    Label()=delete;
    explicit Label(const char* s):name(s) {
        if (name.empty()) throw std::invalid_argument("injected construction failure");
    }
    Label(const Label& other):name(other.name) {
        if (name=="stop") throw std::runtime_error("injected copy failure");
    }
    // detached_count must use physical addresses even for unusual values.
    const Label* operator&() const {return nullptr;}
};

void errors() {
    BlockStore<Label,2> a;
    a.reserve(15);
    CHECK(!a.size());
    THROWS_AS(std::out_of_range,a.prepare(0));
    THROWS_AS(std::out_of_range,a.at(0));
    THROWS_AS(std::invalid_argument,a.emplace_back(""));
    CHECK(a.emplace_back("alpha")==0);
    const auto old=a.snapshot();
    CHECK(a.emplace_back("stop")==1);
    CHECK(a.emplace_back("gamma")==2);
    THROWS_AS(std::out_of_range,old.at(1));
    THROWS_AS(std::out_of_range,a.edit(3));
    auto b=a;
    THROWS_AS(std::runtime_error,a.edit(1));
    CHECK(a.at(1).name=="stop" && !a.detached_count(b));
    a.prepare(0).edit().name="new label";
    CHECK(old[0].name=="alpha" && b[0].name=="alpha" && a[0].name=="new label");
    CHECK(a.detached_count(old)==3 && old.detached_count(a)==1 && a.detached_count(b)==1);
    b.edit(2).name="other";
    CHECK(b.detached_count(a,2)==1 && b.detached_count(a,3)==2);
    auto c=std::move(a);
    CHECK(!a.size() && c.at(0).name=="new label");
    a=c;
    CHECK(!c.detached_count(a));
    a=BlockStore<Label,2>{};
    CHECK(!a.size() && c.size()==3);
}

void disjoint_writers() {
    using Pool=BlockStore<std::vector<U32>>;
    constexpr U32 count=4099;
    Pool rows;
    for (U32 i=0;i<count;++i) CHECK(rows.emplace_back(1u,i)==i);
    const auto baseline=rows.snapshot();
    Executor tasks(4);
    std::vector<Pool::Writer> targets;
    for (U32 round=1;round<=16;++round) {
        const auto saved=rows.snapshot();
        for (U32 i=0;i<count;++i) targets.push_back(rows.prepare(i));
        CHECK(!rows.detached_count(saved));
        tasks.run(count,5,[&](U32,Range range) {
            for (U32 i=range.begin;i<range.end;++i) {
                const auto item=targets[i];
                CHECK(item.read().front()==i);
                if (i%3==1) item.edit().push_back(round);
                CHECK(saved[i].size()==(i%3==1?round:1));
            }
        });
        targets.clear();
        CHECK(rows.detached_count(saved)==(count+1)/3);
        CHECK(rows.detached_count(baseline)==(count+1)/3);
    }
    for (U32 i=0;i<count;++i) {
        CHECK(rows[i].size()==(i%3==1?17:1));
        CHECK(rows[i].back()==(i%3==1?16:i));
        CHECK(baseline[i].size()==1 && baseline[i].front()==i);
    }
}
}
int main() {
    errors();
    disjoint_writers();
}
