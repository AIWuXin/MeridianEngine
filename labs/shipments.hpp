#pragma once
#include "crossing.hpp"
#include <meridian/codec.hpp>

namespace lab {
// Synthetic two-leg consignments, one per journey. Both legs leave at
// dispatch and are settled together on arrival. All rules live in the lab.
class Shipments {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    // A city ships 100,000 units per day, paid at three per unit.
    // Cover even a single receiving account getting all 96,000 days.
    // Legacy scenarios keep exactly the original issuance.
    static constexpr U64 legacy_stock=1'000'000'000,extended_stock=30'000'000'000;
    U64 initial;
    static constexpr U32 destinations=static_cast<U32>(Crossing::sinks.size());
    static constexpr U32 funds=1+destinations;
    static constexpr U32 accounts=2*funds;
    static std::vector<Account> opening(U64 supply) {
        std::vector<Account> a(accounts);
        a[0]={10,supply};
        a[funds]={20,0};
        for (U32 i=1;i<=destinations;++i) {
            a[i]={10,0};
            a[funds+i]={20,supply};
        }
        return a;
    }
    std::vector<TicketId> ticket_=std::vector<TicketId>(Crossing::requests);
    std::vector<Event> keys_;
    std::vector<Instruction> work_;
    std::vector<Transfer> legs_;
    Ledger book_;
    static U32 target(const Crossing& c,U32 id) {
        // Tie each expanded workplace entrance to one of eight receiving
        // accounts. Street nodes do not use the legacy rectangular grid.
        if (c.back) return 1+c.local[id].target%destinations;
        const auto y=c.local[id].target/Crossing::width;
        const auto it=std::find(Crossing::sinks.begin(),Crossing::sinks.end(),y);
        require(it!=Crossing::sinks.end(),"missing sink");
        return 1+static_cast<U32>(it-Crossing::sinks.begin());
    }
    static U64 volume(U32 id) { return 1+id%4; }
    static U64 value(U32 id) { return 3*volume(id); }
    void push(Tick tick,U32 phase,U32 id,Instruction cmd) {
        keys_.push_back({tick,phase,id,0,static_cast<U32>(work_.size())});
        work_.push_back(cmd);
    }
    void clear() { keys_.clear(); work_.clear(); legs_.clear(); }
public:
    explicit Shipments(bool extended=false)
        :initial(extended?extended_stock:legacy_stock),book_(opening(initial)) {
        book_.reserve_capacity(Crossing::requests);
    }
    static constexpr Tick allowance=140;
    U64 sent{},received{},delivered{},on_time{},late_count{},peak_open{},checksum{};
    void step(const Crossing& c,U32 from,std::span<const Arrival> arrived,proof::Manifest* log=nullptr) {
        const auto tick=c.transport.now()-1;
        if (from==c.sent && arrived.empty()) return;
        clear();
        if (from<c.sent) {
            for (U32 i=from;i<c.sent;++i) {
                require(!ticket_[i],"duplicate live ticket");
                const auto dst=target(c,i);
                const auto start=static_cast<U32>(legs_.size());
                legs_.push_back({0,dst,volume(i)});
                legs_.push_back({funds+dst,funds,value(i)});
                push(tick,0,i,{Operation::reserve,0,{start,start+2}});
            }
            if (log) log->transfers=legs_;
            for (auto r:book_.apply(keys_,work_,legs_)) {
                if (log) log->receipts.push_back(r);
                require(r.accepted(),"reservation failed");
                ticket_[r.key.source]=r.ticket;
            }
            clear();
            for (U32 i=from;i<c.sent;++i) push(tick,1,i,{Operation::send,ticket_[i]});
        }
        for (const auto& a:arrived) {
            const auto id=static_cast<U32>(a.id);
            push(tick,2,id,{Operation::receive,ticket_[id]});
        }
        for (auto r:book_.apply(keys_,work_)) {
            if (log) log->receipts.push_back(r);
            const auto id=r.key.source;
            require(r.accepted() && r.ticket==ticket_[id],"settlement failed");
            if (r.key.phase==1) {
                sent+=volume(id);
                continue;
            }
            const auto journey=c.local[id].finish-c.local[id].start-(tick/Crossing::cycle)*Crossing::cycle;
            received+=volume(id);
            ++delivered;
            if (journey<=allowance) on_time+=volume(id);
            else ++late_count;
            checksum=mix64(checksum+draw(r.ticket,id,journey,received));
            ticket_[id]=0;
        }
        peak_open=std::max(peak_open,static_cast<U64>(book_.outstanding()));
        require(book_.outstanding()==c.transport.counts().total() &&
                book_.balance(0).account.stock==initial-sent &&
                book_.balance(funds).account.stock==3*received,"lost inventory in transit");
    }
    U64 audit() const {
        U64 sum=0;
        for (U32 i=1;i<=destinations;++i) sum+=book_.balance(i).account.stock;
        require(sum==received && book_.audit() && received==sent &&
            book_.outstanding()==0 && book_.balance(funds).account.stock==3*received &&
            book_.balance(0).account.stock==initial-sent,"failed ledger audit");
        return mix64(checksum+sent+received+on_time+delivered+late_count);
    }

    struct Frozen {
        Ledger::Frozen state;
        std::array<U64,7> totals;
        void write(ArchiveWriter& out,U32& tag) const {
            write_ledger(out,tag++,state.snapshot());
            out.begin({tag++,1,totals.size()*8ULL});
            out.array<U64>(totals);
            out.end();
        }
    };
    void capture(Frozen& target_image) const {
        book_.freeze_into(target_image.state);
        target_image.totals={sent,received,delivered,on_time,late_count,peak_open,checksum};
    }
    Frozen snapshot() const {
        Frozen result;
        capture(result);
        return result;
    }
    void read(ArchiveReader& in,U32& tag,const Crossing& c) {
        auto state=read_ledger(in,tag++,{accounts,Crossing::requests,Crossing::requests*2});
        std::array<U64,7> values;
        require(in.expect(tag++).bytes==values.size()*8ULL,"invalid shipment counters");
        in.array<U64>(values);
        in.end();
        sent=values[0]; received=values[1]; delivered=values[2]; on_time=values[3];
        late_count=values[4]; peak_open=values[5]; checksum=values[6];
        require(state.accounts.size()==accounts && state.open.size()==c.waiting_for_receipts() &&
                sent<=initial && received<=sent && on_time<=received && late_count<=delivered &&
                state.issued.size()==2 && state.issued[0]==Issuance{10,initial} &&
                state.issued[1]==Issuance{20,initial*destinations},"invalid balances");
        // Reconstruct account balances from the fixed destination table
        // and the last morning receipt of each worker. The sum alone
        // would miss an otherwise balanced credit to the wrong workshop.
        const auto now=c.transport.now();
        const auto days=now?(now-1)/Crossing::cycle:0;
        const auto base=days*Crossing::cycle;
        auto expected=opening(initial);
        U64 shipped=0,landed=0,timely=0,late=0;
        for (U32 id=0;id<Crossing::requests;++id) {
            const auto& person=c.local[id];
            const auto dst=target(c,id);
            const auto arrived=person.finish!=UINT64_MAX && person.finish>=base;
            const auto dispatched=volume(id)*(days+static_cast<U64>(id<c.sent));
            const auto settled=volume(id)*(days+static_cast<U64>(arrived));
            shipped+=dispatched;
            landed+=settled;
            expected[dst].stock+=settled;
            expected[funds+dst].stock-=3*dispatched;
            if (arrived) {
                if (person.finish-base-person.start<=allowance) timely+=volume(id);
                else ++late;
            }
        }
        expected[0].stock-=shipped;
        expected[funds].stock+=3*landed;
        require(expected==state.accounts && state.next==1+days*Crossing::requests+c.sent &&
                shipped==sent && landed==received && delivered==days*Crossing::requests+c.delivered &&
                peak_open>=state.open.size() && peak_open<=Crossing::requests &&
                late_count>=late && late_count-late<=days*Crossing::requests &&
                on_time>=timely && on_time-timely<=days*(Crossing::requests/4)*10 &&
                late_count<=received-on_time && received-on_time<=late_count*4,
                "shipment counters or destination balances do not match attendance");
        for (const auto& b:state.open) {
            auto id=b.origin.source;
            require(!c.returning() && id<c.sent && b.sent && b.sent->source==id && !ticket_[id] &&
                    b.legs.size()==2,"bad shipment link");
            const auto* j=c.transport.find(id);
            const auto dst=target(c,id);
            require(j && j->start==b.origin.tick && b.sent->tick==j->start &&
                    b.id==days*Crossing::requests+id+1 && !b.origin.phase && b.sent->phase==1 &&
                    !b.origin.sequence && !b.sent->sequence &&
                    b.legs[0]==Transfer{0,dst,volume(id)} && b.legs[1]==Transfer{funds+dst,funds,value(id)},
                    "ticket/journey mismatch");
            ticket_[id]=b.id;
        }
        require(book_.restore(std::move(state)) && book_.balance(0).account.stock==initial-sent &&
            book_.balance(funds).account.stock==3*received,"invalid shipment ledger");
    }
    TicketId ticket(U32 id) const { return ticket_.at(id); }
    void check(const Crossing& city) const {
        require(sent>=received && sent<=initial && book_.outstanding()==city.waiting_for_receipts()
                && book_.balance(0).account.stock==initial-sent &&
                book_.balance(funds).account.stock==3*received,"shipment conservation");
    }
    const Booking* lookup(TicketId id) const { return book_.find(id); }
};
} // namespace lab
