#include "check.hpp"
#include <meridian/codec.hpp>
#include <algorithm>
#include <array>
#include <random>
#include <sstream>
#include <thread>
#include <barrier>
using namespace meridian;
using U32=std::uint32_t;
using U64=std::uint64_t;
using Op=Operation;

LedgerState roundtrip(const LedgerState& data,LedgerLimits limits={}) {
    std::ostringstream os(std::ios::binary);
    ArchiveWriter w(os,{4,5,6});
    write_ledger(w,12,data);
    w.finish();
    std::istringstream is(os.str(),std::ios::binary);
    ArchiveReader r(is);
    auto state=read_ledger(r,12,limits);
    r.finish();
    CHECK(state==data);
    return state;
}
Receipt post(Ledger& ledger,Instruction cmd,std::span<const Transfer> legs={}) {
    auto tick=ledger.cursor().value_or(Event{}).tick+1;
    return ledger.apply(std::array{Event{tick,0,0,0,0}},std::array{cmd},legs)[0];
}
void atomic() {
    Ledger l({{7,50,100},{7,10,50},{9,0,20},{9,25,100}});
    CHECK(l.accounts()==4 && l.issued().size()==2 && l.audit());
    const auto before=l.snapshot();
    const std::array legs{Transfer{0,1,12},Transfer{0,1,9},Transfer{3,2,13}};
    const Instruction all{Op::reserve,0,{0,3}};
    auto a=post(l,all,legs);
    CHECK(a.accepted() && a.ticket==1 && l.balance(0).held==21 && l.balance(1).inbound==21);
    CHECK(l.balance(2).space()==7 && l.balance(3).available()==12);
    CHECK(l.find(a.ticket)->origin==a.key && !l.find(a.ticket)->sent && l.audit());
    auto b=post(l,all,legs);
    CHECK(!b.accepted() && b.result==Result::full && b.account==1 &&
          b.required==21 && b.available==19);
    CHECK(l.outstanding()==1 && l.balance(0).held==21 && l.balance(2).inbound==13);
    CHECK(post(l,{Op::receive,1}).result==Result::wrong_stage);
    auto captured=l.freeze();
    auto saved=roundtrip(l.snapshot());
    CHECK(post(l,{Op::cancel,1}).accepted());
    CHECK(l.snapshot().accounts==before.accounts && !l.outstanding() && l.audit());
    CHECK(captured.snapshot()==saved);
    CHECK(l.restore(saved));
    auto send=post(l,{Op::send,1});
    CHECK(send.accepted() && l.find(1)->sent==send.key);
    CHECK(l.balance(0).account.stock==29 && !l.balance(0).held && l.balance(1).inbound==21);
    CHECK(post(l,{Op::send,1}).result==Result::wrong_stage);
    CHECK(post(l,{Op::cancel,1}).result==Result::wrong_stage);
    auto moving=roundtrip(l.snapshot());
    THROWS_AS(ArchiveError,roundtrip(moving,{4,1,2}));
    THROWS_AS(ArchiveError,roundtrip(moving,{4,0,3}));
    THROWS_AS(ArchiveError,roundtrip(moving,{3,1,3}));
    CHECK(l.restore(moving) && l.audit());
    auto malformed=moving;
    malformed.open[0].legs[0].amount++;
    CHECK(!l.restore(malformed) && l.snapshot()==moving);
    malformed=moving;
    malformed.open[0].sent=malformed.open[0].origin;
    CHECK(!l.restore(malformed) && l.snapshot()==moving);
    malformed=moving;
    malformed.cursor.reset();
    CHECK(!l.restore(malformed) && l.snapshot()==moving);
    CHECK(post(l,{Op::receive,1}).accepted());
    CHECK(!l.outstanding() && !l.find(1) && l.balance(1).account.stock==31);
    CHECK(l.balance(2).account.stock==13 && l.balance(1).inbound==0);
    CHECK(post(l,{Op::receive,1}).result==Result::missing && l.audit());
    auto rejected=post(l,{Op::settle,0,{0,1}},std::array{Transfer{0,1,30}});
    CHECK(rejected.result==Result::insufficient && rejected.account==0 && rejected.available==29);
    CHECK(post(l,{Op::settle,0,{0,1}},std::array{Transfer{1,0,30}}).accepted());
    CHECK(l.balance(0).account.stock==59 && l.audit());
}
void errors() {
    THROWS_AS(std::invalid_argument,Ledger({{0,2,1}}));
    THROWS_AS(std::invalid_argument,Ledger({{31,UINT64_MAX},{31,1}}));
    Ledger l({{0,UINT64_MAX},{0,0},{1,0}});
    const std::array legs{Transfer{0,1,UINT64_MAX},Transfer{0,1,1}};
    CHECK(post(l,{Op::reserve,0,{0,2}},legs).result==Result::overflow);
    CHECK(post(l,{Op::reserve,0,{0,1}},std::array{Transfer{0,2,2}}).result==Result::wrong_token);
    CHECK(post(l,{Op::reserve,0,{0,1}},std::array{Transfer{2,2,1}}).result==Result::invalid);
    CHECK(post(l,{Op::reserve,0,{0,1}},std::array{Transfer{0,1,0}}).result==Result::invalid);
    CHECK(post(l,{Op::reserve,0,{0,1}},std::array{Transfer{0,3,1}}).result==Result::invalid);
    const auto before=l.snapshot();
    const Event key{100,1,1,1,0};
    const std::array cmd{Instruction{Op::settle,0,{1,2}}};
    THROWS_AS(std::invalid_argument,l.apply(std::array{key,key},cmd,legs));
    THROWS_AS(std::invalid_argument,l.apply(std::array{key,Event{120,1,1,1,1}},cmd,legs));
    THROWS_AS(std::invalid_argument,l.apply(std::array{*l.cursor()},cmd,legs));
    THROWS_AS(std::invalid_argument,l.apply(std::array{key},cmd));
    CHECK(l.snapshot()==before && l.audit());
    CHECK(post(l,{Op::settle,0,{0,1}},legs).accepted());
    CHECK(l.balance(1).account.stock==UINT64_MAX && l.audit());
}
void stress() {
    std::vector<Account> accounts(32,{7,1000,2000});
    Ledger a(accounts),b(accounts);
    std::mt19937 rnd(3301);
    for(U32 tick=1;tick<140;++tick) {
        std::vector<Transfer> legs;
        std::vector<Instruction> cmd;
        std::vector<Event> events;
        auto push=[&](Instruction x) {
            auto i=static_cast<U32>(cmd.size());
            events.push_back({tick,0,i%7,i,i});
            cmd.push_back(x);
        };
        const auto current=a.snapshot();
        for (const auto& item:current.open) {
            if (rnd()%4==0) continue;
            push({item.sent?Op::receive:rnd()%3?Op::send:Op::cancel,item.id});
        }
        for(U32 j=0;j<40;++j) {
            const auto base=static_cast<U32>(legs.size());
            for (U32 k=0;k<2;++k) legs.push_back({static_cast<U32>(rnd()%32),
                static_cast<U32>(rnd()%32),1+rnd()%90});
            push({j%3?Op::reserve:Op::settle,0,{base,base+2}});
        }
        auto left=a.apply(events,cmd,legs);
        std::shuffle(events.begin(),events.end(),rnd);
        auto right=b.apply(events,cmd,legs);
        CHECK(std::equal(left.begin(),left.end(),right.begin(),right.end()));
        CHECK(a.audit() && b.audit() && a.snapshot()==b.snapshot());
        if (tick%11==0) {
            auto state=roundtrip(a.snapshot());
            std::shuffle(state.open.begin(),state.open.end(),rnd);
            CHECK(b.restore(std::move(state)));
        }
    }
}
void reuse() {
    Ledger l({{1,50000},{1,0}});
    Ledger::Frozen buffer;
    const std::array legs{Transfer{0,1,2},Transfer{0,1,3}};
    const Instruction both{Op::reserve,0,{0,2}};
    std::vector<TicketId> ids;
    for (U32 wave=0;wave<5;++wave) {
        for (U32 i=0;i<511;++i) {
            auto rec=post(l,both,legs);
            CHECK(rec.accepted());
            ids.push_back(rec.ticket);
        }
        l.freeze_into(buffer);
        CHECK(buffer.snapshot()==l.snapshot());
        l.reserve_capacity(32768);
        l.reserve_capacity(1);
        CHECK(l.snapshot()==buffer.snapshot());
        CHECK(l.restore(buffer.snapshot()) && l.snapshot()==buffer.snapshot());
        auto malformed=buffer.snapshot();
        ++malformed.cursor->payload;
        CHECK(!l.restore(malformed));
        for (auto id:ids) {
            CHECK(l.find(id) && l.find(id)->legs.size()==2);
            if ((id^wave)&1u) {
                CHECK(post(l,{Op::send,id}).accepted());
                CHECK(post(l,{Op::receive,id}).accepted());
            } else CHECK(post(l,{Op::cancel,id}).accepted());
            CHECK(!l.find(id));
        }
        CHECK(l.audit() && !l.outstanding() && buffer.snapshot().open.size()==ids.size());
        l.freeze_into(buffer);
        CHECK(buffer.snapshot()==l.snapshot());
        ids.clear();
    }
    const auto id=post(l,both,legs).ticket;
    CHECK(post(l,{Op::send,id}).accepted());
    auto bad=l.snapshot();
    bad.cursor->payload++;
    CHECK(!l.restore(bad) && l.audit());
}
void pinned_pages() {
    Ledger bank({{1,1'000'000},{1,0}});
    const std::array legs{Transfer{0,1,2},Transfer{0,1,3}};
    const Instruction hold{Op::reserve,0,{0,2}};
    for (U32 i=1;i<=4096;++i) CHECK(post(bank,hold,legs).ticket==i);
    auto all=bank.freeze();
    auto first=all.snapshot();
    CHECK(all.pages()==64 && all.outstanding()==4096);
    std::barrier gate(2);
    std::jthread reader([&] {
        gate.arrive_and_wait();
        for (U32 i=0;i<12;++i) CHECK(all.snapshot()==first);
    });
    gate.arrive_and_wait();
    for (U32 i=1;i<=4096;++i) {
        if (i%64) CHECK(post(bank,{Op::cancel,i}).accepted());
        else CHECK(post(bank,{Op::send,i}).accepted());
    }
    auto sparse=bank.freeze();
    CHECK(sparse.pages()==64 && sparse.outstanding()==64);
    auto second=sparse.snapshot();
    for (U32 i=1;i<=64;++i) CHECK(post(bank,{Op::receive,i*64u}).accepted());
    CHECK(!bank.freeze().pages() && !bank.outstanding());
    for (U32 i=1;i<=4097;++i) CHECK(post(bank,hold,legs).ticket==4096u+i);
    CHECK(bank.freeze().pages()==65 && bank.audit());
    reader.join();
    CHECK(first==all.snapshot() && second==sparse.snapshot());
    CHECK(bank.restore(first) && bank.snapshot()==all.snapshot());
    auto saved=all;
    all.clear();
    CHECK(all.snapshot()==LedgerState{} && !all.outstanding() && !all.pages());
    CHECK(saved.snapshot()==first && bank.snapshot()==first);
    CHECK(bank.restore(second) && bank.snapshot()==sparse.snapshot() && bank.audit());
    bank.freeze_into(all);
    CHECK(all.pages()==1 && all.outstanding()==64 && all.snapshot()==second);
    CHECK(saved.snapshot()==first);
}
int main() {
    pinned_pages();
    reuse();
    atomic();
    errors();
    stress();
}
