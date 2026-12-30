#include "check.hpp"
#include <meridian/paged_table.hpp>
#include <meridian/codec.hpp>
#include <atomic>
#include <sstream>
#include <thread>
#include <vector>

using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
using Flat=Table<U32,std::int16_t,U64,U32>;
template<U32 N> using Paged=PagedTable<N,U32,std::int16_t,U64,U32>;
template<class T> std::string encode(const T& table) {
    std::ostringstream os(std::ios::binary);
    ArchiveWriter w(os,{1,2,3});
    write_table(w,1,table);
    w.finish();
    return os.str();
}
template<U32 N> Paged<N> load(const std::string& bytes,U32 limit=10000) {
    std::istringstream input(bytes,std::ios::binary);
    ArchiveReader r(input);
    auto table=Paged<N>::read(r,1,limit);
    r.finish();
    return table;
}
template<U32 N> void model() {
    Flat f;
    Paged<N> t;
    CHECK(encode(f)==encode(t));
    CHECK(load<N>(encode(t),0).size()==0);
    THROWS_AS(std::out_of_range,t.page(0));
    THROWS_AS(std::out_of_range,t.edit(UINT32_MAX));
    CHECK(f.append(37)==t.append(37));
    for (U32 i=0;i<37;++i) {
        CHECK(f.erase(f.handle_at(i)) && t.erase(t.handle_at(i)));
    }
    auto empty=t.snapshot();
    CHECK(empty.shared_pages_with(t)==t.page_count());
    CHECK(encode(f)==encode(empty));
    for (U32 i=0;i<2000;++i) {
        const auto r=draw(265,i,18,0);
        const auto slot=static_cast<U32>(r%t.extent());
        const auto id=f.handle_at(slot);
        CHECK(id==t.handle_at(slot) && f.contains(id)==t.contains(id));
        switch (r%5) {
            case 0:
                CHECK(t.erase(id)==f.erase(id));
                CHECK(!t.erase(id));
                break;
            case 1:
            case 2:
                CHECK(t.create()==f.create());
                break;
            case 3: {
                const auto count=static_cast<U32>(r>>62);
                CHECK(t.append(count)==f.append(count));
                break;
            }
            default: {
                if (!id.generation) break;
                auto page=t.edit(slot/N);
                CHECK(page.handle(slot%N)==id && page.handle(page.size())==Handle{});
                CHECK(page.first()+slot%N==slot);
                f.column<0>()[slot]=page.template column<0>()[slot%N]=i;
                f.column<1>()[slot]=page.template column<1>()[slot%N]=static_cast<std::int16_t>(-17);
                f.column<2>()[slot]=page.template column<2>()[slot%N]=r;
                break;
            }
        }
        CHECK(t.size()==f.size() && t.extent()==f.extent());
        if (i%173==0) {
            auto bytes=encode(f);
            CHECK(encode(t)==bytes);
            t=load<N>(bytes);
            CHECK(encode(t)==bytes && encode(load<32>(bytes))==bytes);
            THROWS_AS(ArchiveError,load<N>(bytes,t.extent()-1));
        }
    }
    CHECK(empty.size()==0 && empty.extent()==37);
    for (U32 i=37;i;--i) CHECK(empty.create().slot==i-1);
    auto moved=std::move(t);
    CHECK(!t.extent() && !t.size() && encode(moved)==encode(f));
    t=std::move(moved);
    CHECK(!moved.extent() && !moved.size() && moved.create()==Handle{0,1});
    auto flat=std::move(f);
    CHECK(!f.extent() && !f.size() && f.create()==Handle{0,1});
    CHECK(encode(flat)==encode(t));
    f=std::move(flat);
    CHECK(flat.size()==0 && flat.extent()==0);
    THROWS_AS(std::length_error,t.append(UINT32_MAX));
}
void retirement() {
    Flat f;
    f.append(9);
    auto next=f.image();
    next.generations[1]=UINT32_MAX;
    CHECK(f.restore(std::move(next)));
    auto t=load<4>(encode(f));
    auto copy=t.snapshot();
    CHECK(t.erase(t.handle_at(1)));
    CHECK(t.create().slot==9);
    CHECK(copy.handle_at(1).generation==UINT32_MAX);
    CHECK(t.shared_pages_with(copy)==2);
    CHECK(t.size()==9 && load<4>(encode(t)).size()==9);
}
void concurrency() {
    Paged<64> t;
    t.append(65536);
    const auto before=encode(t);
    std::atomic<bool> started{false};
    std::jthread worker([version=t.snapshot(),&started,&before] {
        started.store(true);
        for(int i=0;i<4;++i) CHECK(encode(version)==before);
    });
    while(!started.load()) std::this_thread::yield();
    for (U32 p=0;p<t.page_count();++p) {
        auto page=t.edit(p);
        auto c=page.column<0>();
        std::fill(c.begin(),c.end(),UINT32_MAX);
    }
    worker.join();
    CHECK(encode(t)!=before && t.page(77).column<0>()[11]==UINT32_MAX);
    auto extra=t.snapshot();
    CHECK(t.shared_pages_with(extra)==t.page_count());
    t.edit(9).column<0>()[5]=45;
    CHECK(extra.page(9).column<0>()[5]==UINT32_MAX);
    CHECK(t.shared_pages_with(extra)==t.page_count()-1);
}
int main() {
    model<1>();
    model<8>();
    model<512>();
    retirement();
    concurrency();
}
