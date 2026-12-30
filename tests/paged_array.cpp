#include "check.hpp"
#include <meridian/detail/paged_array.hpp>
#include <algorithm>
#include <array>
#include <barrier>
#include <cstdint>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
using meridian::detail::PagedArray;

struct Fragile {
    static inline int fail_after=-1;
    int value=5;
    Fragile() {
        if (fail_after==0) throw std::runtime_error("injected growth failure");
        if (fail_after>0) --fail_after;
    }
    Fragile(const Fragile& other):value(other.value) {
        if (value==7) throw std::runtime_error("injected fork failure");
    }
};

void boundary() {
    constexpr U32 limit=3499;
    std::vector<U32> values;
    PagedArray<U32,8> m;
    for (U32 n=1;n<=limit;n+=7) {
        const auto before=m;
        const auto old=m.size();
        m.reserve(n+10);
        CHECK(m.size()==old && !m.detached_bytes(before));
        m.grow(n);
        for (auto i=old;i<n;++i) {
            CHECK(!m[i]);
            values.push_back(i+1);
            m.edit(i)=i+1;
        }
        CHECK(before.size()==old);
        CHECK(std::equal(values.begin(),values.begin()+old,before.flatten().begin()));
        CHECK(m.flatten()==values);
        const auto changed=m.pages()-old/8;
        CHECK(m.detached_bytes(before)==changed*8*sizeof(U32));
        CHECK(before.detached_bytes(m)==(old%8?8*sizeof(U32):0));
    }
    THROWS_AS(std::invalid_argument,m.grow(0));
    THROWS_AS(std::out_of_range,m.page(m.pages()));
    THROWS_AS(std::out_of_range,m.edit_page(UINT32_MAX));
    const PagedArray<U32,8> reader(values);
    CHECK(reader.flatten()==values);
    auto copy=reader;
    std::array<U32,6> pages{0,31,32,63,64,reader.pages()-1};
    for (auto p:pages) {
        auto page=copy.edit_page(p);
        CHECK(reader.page(p).size()==page.size() && page.data()!=reader.page(p).data());
        std::fill(page.begin(),page.end(),0u);
    }
    CHECK(reader.flatten()==values);
    CHECK(copy.detached_bytes(reader)==pages.size()*8*sizeof(U32));
    auto moved=std::move(copy);
    CHECK(!copy.pages() && !copy.size() && !copy.detached_bytes(moved));
    copy.grow(4);
    CHECK(!copy[0] && reader[0]==1 && !moved[0]);
    copy=moved;
    moved=m;
    CHECK(!moved.detached_bytes(m) && copy[0]==0 && moved[0]==1);
}

void rollback() {
    PagedArray<Fragile,2> a(17);
    a.edit(9).value=7;
    const auto b=a;
    Fragile::fail_after=57;
    THROWS_AS(std::runtime_error,a.reserve(400));
    CHECK(a.size()==17 && !a.detached_bytes(b));
    Fragile::fail_after=-1;
    a.grow(400);
    CHECK(a[70].value==5 && a[399].value==5);
    THROWS_AS(std::runtime_error,a.edit(8));
    CHECK(&a[9]==&b[9] && a[9].value==7 && a[8].value==5);
    a.edit(0).value=13;
    CHECK(b[0].value==5 && a[0].value==13 && &a[2]==&b[2]);
}

// Writers work on independent snapshots. A late directory split may copy
// page references while the owner of a sibling snapshot is releasing them.
void concurrent() {
    constexpr U32 n=32777,threads=4;
    PagedArray<U64,8> base(n);
    for (U32 i=0;i<n;++i) base.edit(i)=i;
    std::barrier<> ready(threads+1);
    std::array<std::jthread,threads> writers;
    for (U32 i=0;i<threads;++i) {
        writers[i]=std::jthread([local=base,i,&ready]() mutable {
            ready.arrive_and_wait();
            for (U32 k=0;k<24;++k) {
                auto saved=local;
                for (U32 j=0;j<n;j+=13) local.edit((j+i)%n)+=1;
                for (U32 j=0;j<n;j+=13) CHECK(saved[(j+i)%n]+1==local[(j+i)%n]);
                CHECK(local.detached_bytes(saved)==((n+12)/13)*8*sizeof(U64));
            }
        });
    }
    ready.arrive_and_wait();
    for (U32 i=0;i<n;++i) base.edit(i)=n-i;
    for (auto& t:writers) t.join();
    for (U32 i=0;i<n;++i) CHECK(base[i]==n-i);
}
}

int main() {
    boundary();
    rollback();
    concurrent();
}
