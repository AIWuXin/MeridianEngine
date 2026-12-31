#include "check.hpp"
#include <meridian/renewal_wheel.hpp>
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
using namespace meridian;
using Id=std::uint32_t;
void compare() {
    constexpr Id n=751;
    for (auto seed:{1,2,175}) {
        RenewalWheel<23> a(0,n),b(0,n);
        for (Id k=n;k>0;--k) {
            const Id id=k-1;
            const auto first=draw(seed,id,0,0)%24;
            CHECK(a.push(id,first) && b.push(id,first));
        }
        std::array<Tick,n> hits{},expected{};
        while (a.now()<5000) {
            auto end=a.now()+1+draw(seed,a.now(),0,19)%23;
            auto next=[&](Id id,Tick t){return t+1+draw(seed,id,1,t)%23;};
            std::vector<Renewal> renew;
            for (const auto& entry:a.due_until(end)) {
                auto t=entry.at;
                CHECK(t>=a.now() && t<end);
                do {
                    ++hits.at(entry.id);
                    t=next(entry.id,t);
                } while (t<end);
                renew.push_back({t});
            }
            while (b.now()<end) {
                std::vector<Renewal> one;
                for (auto id:b.due()) {
                    ++expected.at(id);
                    one.push_back({next(id,b.now())});
                }
                CHECK(b.renew(one));
            }
            CHECK(a.renew_until(end,renew));
            CHECK(a.now()==b.now() && a.size()==n && hits==expected);
            std::array<Tick,n> x{},y{};
            a.each([&](Id i,Tick at){x.at(i)=at;});
            b.each([&](Id i,Tick at){y.at(i)=at;});
            CHECK(x==y);
        }
    }
}
void reject() {
    RenewalWheel<7> w(9,8);
    CHECK(w.push(5,12) && w.push(3,12) && w.push(7,14));
    THROWS_AS(std::out_of_range,w.due_until(9));
    THROWS_AS(std::out_of_range,w.due_until(18));
    const auto a=w.due_until(14);
    CHECK(a.size()==2 && a.front().id==3 && a.back().id==5 && a.back().at==12);
    std::array<Renewal,2> proposals{{{14},{20}}};
    CHECK(!w.renew_until(14,{}));
    CHECK(!w.renew_until(13,proposals));
    proposals[1].next=13;
    CHECK(!w.renew_until(14,proposals));
    proposals[1].next=21;
    CHECK(!w.renew_until(14,proposals));
    proposals[1].next=20;
    CHECK(w.now()==9 && w.push(1,10));
    CHECK(!w.renew_until(14,proposals)); // stale reservation list
    CHECK(w.due_until(14).size()==3);
    std::array<Renewal,3> all{{{14},{14},{20}}};
    CHECK(w.renew_until(14,all));
    CHECK(std::ranges::equal(w.due(),std::array<Id,3>{1,3,7}) && w.size()==4);
    CHECK(!w.renew_until(14,all));
    RenewalWheel<3> last(UINT64_MAX-2,2);
    CHECK(last.push(0,UINT64_MAX-2));
    const auto end=last.due_until(UINT64_MAX);
    CHECK(end.size()==1 && end[0].id==0);
    Renewal no{UINT64_MAX};
    CHECK(!last.renew_until(UINT64_MAX,{&no,1}));
    CHECK(last.now()==UINT64_MAX-2);
}
}
int main() {
    reject();
    compare();
    std::cout<<"renewal_windows=PASS\n";
}
