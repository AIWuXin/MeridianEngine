#include <meridian/ledger.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace meridian {
namespace {
using U32=std::uint32_t;
bool add(Quantity& a,Quantity b) noexcept {
    if (b>UINT64_MAX-a) return false;
    a+=b;
    return true;
}
bool before(const Event& a,const Event& b) noexcept {
    return std::tie(a.tick,a.phase,a.source,a.sequence)<std::tie(b.tick,b.phase,b.source,b.sequence);
}
bool valid_time(const Event& e) noexcept { return e.tick!=UINT64_MAX; }
struct Change { AccountId account; Quantity out{},in{}; };
struct Changes {
    std::array<Change,max_legs*2> entries;
    U32 count{};
    Change& locate(AccountId id) noexcept {
        for (U32 i=0;i<count;++i) if (entries[i].account==id) return entries[i];
        entries[count]={id,0,0};
        return entries[count++];
    }
};
}

struct Ledger::Impl {
    std::optional<Event> cursor;
    TicketId next=1;
    std::vector<Balance> data;
    std::vector<Issuance> issued;
    // Share immutable ticket pages with save workers. A receiver only
    // updates the private occupancy mask. Fill the oldest available page
    // first, so a burst of new arrivals need not detach one page per id.
    std::unordered_map<TicketId,std::size_t> open;
    struct Block {Page page;std::size_t next=SIZE_MAX;};
    std::vector<Block> blocks;
    std::size_t head=SIZE_MAX,tail=SIZE_MAX;
    std::vector<Event> keys;
    std::vector<Receipt> results;
    std::size_t hint=0;
    void reserve_capacity(std::size_t n) {
        if (n<=hint) return;
        blocks.reserve(1+(n-1)/64);
        if (n>open.size()) open.reserve(n);
        hint=n;
    }

    const Booking& read(std::size_t index) const noexcept {
        return blocks[index/64].page.records.read()[index%64];
    }
    void enqueue(std::size_t page) noexcept {
        if (tail==SIZE_MAX) head=page;
        else blocks[tail].next=page;
        tail=page;
        blocks[tail].next=SIZE_MAX;
    }
    void release(std::size_t index) noexcept {
        auto& mask=blocks[index/64].page.live;
        if (mask==UINT64_MAX) enqueue(index/64);
        mask&=~(UINT64_C(1)<<(index%64));
    }
    template<class Write> void insert(TicketId id,Write&& write) {
        if (head==SIZE_MAX) {
            if (blocks.size()>=SIZE_MAX/64) throw std::length_error("too many bookings");
            blocks.emplace_back();
            enqueue(blocks.size()-1);
        }
        auto& b=blocks[head];
        const auto bit=static_cast<std::size_t>(std::countr_zero(~b.page.live));
        write(b.page.records.edit()[bit]);
        open.emplace(id,head*64+bit);
        b.page.live|=UINT64_C(1)<<bit;
        if (b.page.live==UINT64_MAX) {
            head=b.next;
            if (head==SIZE_MAX) tail=SIZE_MAX;
        }
    }

    bool valid_leg(const Transfer& x) const noexcept {
        return x.from<data.size() && x.to<data.size() && x.from!=x.to && x.amount;
    }

    // A hold consumes source availability and future destination capacity.
    // No credit from another leg may finance this operation.
    Receipt reserve(Event key,bool instant,std::span<const Transfer> legs) {
        Changes delta;
        for (auto x:legs) {
            if (!valid_leg(x)) return {key,Result::invalid,0};
            if (data[x.from].account.token!=data[x.to].account.token)
                return {key,Result::wrong_token,0,x.to};
            if (!add(delta.locate(x.from).out,x.amount)) return {key,Result::overflow,0,x.from};
            if (!add(delta.locate(x.to).in,x.amount)) return {key,Result::overflow,0,x.to};
        }
        for (U32 i=0;i<delta.count;++i) {
            const auto [id,out,in]=delta.entries[i];
            const auto& b=data[id];
            if (out>b.available()) return {key,Result::insufficient,0,id,out,b.available()};
            if (in>b.space()) return {key,Result::full,0,id,in,b.space()};
        }
        TicketId id=0;
        if (!instant) {
            if (next==UINT64_MAX) return {key,Result::exhausted,0};
            id=next;
            insert(id,[&](Booking& record) {
                record.id=id;
                record.origin=key;
                record.sent.reset();
                record.legs.assign(legs.begin(),legs.end());
            });
            ++next;
        }
        for (U32 i=0;i<delta.count;++i) {
            const auto& d=delta.entries[i];
            auto& b=data[d.account];
            if (instant) b.account.stock=b.account.stock-d.out+d.in;
            else {
                b.held+=d.out;
                b.inbound+=d.in;
            }
        }
        return {key,Result::accepted,id};
    }
    Receipt act(Event key,const Instruction& cmd,std::span<const Transfer> legs) {
        switch(cmd.op) {
            case Operation::reserve:
            case Operation::settle:
                if (cmd.ticket || !cmd.legs.size() || cmd.legs.size()>max_legs)
                    return {key,Result::invalid,cmd.ticket};
                return reserve(key,cmd.op==Operation::settle,legs.subspan(cmd.legs.begin,cmd.legs.size()));
            case Operation::send:
            case Operation::receive:
            case Operation::cancel: break;
            default: return {key,Result::invalid,cmd.ticket};
        }
        const auto id=cmd.ticket;
        if (!id || cmd.legs.begin || cmd.legs.end) return {key,Result::invalid,id};
        const auto it=open.find(id);
        if (it==open.end()) return {key,Result::missing,id};
        const auto slot=it->second;
        if (read(slot).sent.has_value()!=(cmd.op==Operation::receive))
            return {key,Result::wrong_stage,id};
        // Detach before debiting. All operations after this point are
        // allocation-free and cannot fail for a validated booking.
        if (cmd.op==Operation::send) blocks[slot/64].page.records.edit()[slot%64].sent=key;
        for (const auto& x:read(slot).legs) {
            auto& src=data[x.from];
            auto& dst=data[x.to];
            if (cmd.op==Operation::send) {
                src.held-=x.amount;
                src.account.stock-=x.amount;
            } else {
                dst.inbound-=x.amount;
                if (cmd.op==Operation::cancel) src.held-=x.amount;
                else dst.account.stock+=x.amount;
            }
        }
        if (cmd.op!=Operation::send) {
            release(slot);
            open.erase(it);
        }
        return {key,Result::accepted,id};
    }

    bool load(LedgerState state,bool initialize) {
        if (state.accounts.size()>UINT32_MAX || !state.next ||
            (state.cursor && !valid_time(*state.cursor)) ||
            (!state.cursor && (state.next!=1 || !state.open.empty()))) return false;
        cursor=state.cursor;
        next=state.next;
        data.reserve(state.accounts.size());
        std::map<U32,Quantity> totals;
        for (auto a:state.accounts) {
            if (a.stock>a.capacity || !add(totals[a.token],a.stock)) return false;
            data.push_back({a});
        }
        std::sort(state.open.begin(),state.open.end(),[](auto& a,auto& b){return a.id<b.id;});
        std::vector<Event> stamps;
        stamps.reserve(state.open.size()*2);
        TicketId prior=0;
        std::optional<Event> previous;
        if (state.open.size()>hint) open.reserve(state.open.size());
        if (!state.open.empty()) blocks.reserve(1+(state.open.size()-1)/64);
        for (auto& b:state.open) {
            if (b.id<=prior || b.id>=next || b.legs.empty() || b.legs.size()>max_legs ||
                (previous && !before(*previous,b.origin)) ||
                (!before(b.origin,*cursor) && b.origin!=*cursor) ||
                (b.sent && (!before(b.origin,*b.sent) ||
                    (!before(*b.sent,*cursor) && *b.sent!=*cursor)))) return false;
            stamps.push_back(b.origin);
            if (b.sent) stamps.push_back(*b.sent);
            for (const auto& x:b.legs) {
                if (!valid_leg(x)) return false;
                auto& a=data[x.from];
                auto& d=data[x.to];
                if (a.account.token!=d.account.token || x.amount>d.space()) return false;
                d.inbound+=x.amount;
                if (b.sent) {
                    if (!add(totals[a.account.token],x.amount)) return false;
                } else {
                    if (x.amount>a.available()) return false;
                    a.held+=x.amount;
                }
            }
            previous=b.origin;
            prior=b.id;
            insert(prior,[&](Booking& to){to=std::move(b);});
        }
        if (!order_events(stamps)) return false;
        for (auto [token,amount]:totals) issued.push_back({token,amount});
        return initialize || issued==state.issued;
    }
};

Ledger::Ledger(std::vector<Account> accounts) : impl_(std::make_unique<Impl>()) {
    LedgerState state;
    state.accounts=std::move(accounts);
    if (!impl_->load(std::move(state),true)) throw std::invalid_argument("invalid issuance");
}
Ledger::~Ledger()=default;
Ledger::Ledger(Ledger&&) noexcept=default;
Ledger& Ledger::operator=(Ledger&&) noexcept=default;
void Ledger::reserve_capacity(std::size_t n) { impl_->reserve_capacity(n); }
Balance Ledger::balance(AccountId id) const { return impl_->data.at(id); }
std::size_t Ledger::accounts() const noexcept { return impl_->data.size(); }
std::size_t Ledger::outstanding() const noexcept { return impl_->open.size(); }
std::span<const Issuance> Ledger::issued() const noexcept { return impl_->issued; }
std::optional<Event> Ledger::cursor() const noexcept { return impl_->cursor; }
const Booking* Ledger::find(TicketId id) const noexcept {
    const auto it=impl_->open.find(id);
    return it==impl_->open.end()?nullptr:&impl_->read(it->second);
}
std::span<const Receipt> Ledger::apply(std::span<const Event> events,
        std::span<const Instruction> instructions,std::span<const Transfer> transfers) {
    auto& p=*impl_;
    p.keys.assign(events.begin(),events.end());
    if (!order_events(p.keys) || (!p.keys.empty() &&
        (!valid_time(p.keys.back()) || (p.cursor && !before(*p.cursor,p.keys.front())))))
        throw std::invalid_argument("invalid or repeated posting key");
    for (auto& e:p.keys) {
        if (e.payload>=instructions.size()) throw std::invalid_argument("invalid instruction index");
        const auto range=instructions[e.payload].legs;
        if (range.begin>range.end || range.end>transfers.size())
            throw std::invalid_argument("invalid transfer range");
    }
    p.results.clear();
    p.results.reserve(p.keys.size());
    for (auto e:p.keys) {
        p.results.push_back(p.act(e,instructions[e.payload],transfers));
        p.cursor=e;
    }
    return p.results;
}
Ledger::Frozen Ledger::freeze() const {
    Frozen result;
    freeze_into(result);
    return result;
}
void Ledger::Frozen::clear() noexcept {
    pages_.clear();
    base_.cursor.reset();
    base_.next=1;
    base_.accounts.clear();
    base_.issued.clear();
    open_=0;
}
void Ledger::freeze_into(Frozen& result) const {
    const auto& p=*impl_;
    result.clear();
    result.base_.cursor=p.cursor;
    result.base_.next=p.next;
    result.base_.issued=p.issued;
    result.base_.accounts.reserve(p.data.size());
    for (const auto& b:p.data) result.base_.accounts.push_back(b.account);
    result.open_=p.open.size();
    if (!p.open.empty()) {
        result.pages_.reserve(std::min(p.open.size(),p.blocks.size()));
        for (auto& b:p.blocks) if (b.page.live) result.pages_.push_back(b.page);
    }
}
LedgerState Ledger::Frozen::snapshot() const {
    LedgerState state=base_;
    state.open.reserve(open_);
    for (const auto& b:pages_) {
        const auto& data=b.records.read();
        for (auto bits=b.live;bits;bits&=bits-1)
            state.open.push_back(data[std::countr_zero(bits)]);
    }
    std::sort(state.open.begin(),state.open.end(),[](auto& a,auto& b){return a.id<b.id;});
    return state;
}
LedgerState Ledger::snapshot() const { return freeze().snapshot(); }
bool Ledger::restore(LedgerState state) {
    auto other=std::make_unique<Impl>();
    other->reserve_capacity(impl_->hint);
    if (!other->load(std::move(state),false)) return false;
    impl_.swap(other);
    return true;
}
bool Ledger::audit() const {
    Impl check;
    return check.load(snapshot(),false) && check.data==impl_->data;
}
} // namespace meridian
