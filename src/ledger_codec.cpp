#include <meridian/codec.hpp>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr U64 head_bytes=52;
constexpr U64 payload(U32 accounts,U32 issued,U32 open,U32 legs) {
    return 20ULL*accounts+12ULL*issued+64ULL*open+16ULL*legs;
}
void stamp(ArchiveWriter& out,Event e) {
    out.integer(e.tick);
    out.array<U32>(std::array{e.phase,e.source,e.sequence,e.payload});
}
Event stamp(ArchiveReader& in) {
    const auto t=in.integer<Tick>();
    std::array<U32,4> a;
    in.array<U32>(a);
    return {t,a[0],a[1],a[2],a[3]};
}
void optional_stamp(ArchiveWriter& out,const std::optional<Event>& e) {
    out.integer<U32>(e.has_value()?1:0);
    stamp(out,e.value_or(Event{}));
}
std::optional<Event> optional_stamp(ArchiveReader& in) {
    const auto present=in.integer<U32>();
    const auto e=stamp(in);
    if (present==1) return e;
    if (present || e!=Event{}) throw ArchiveError("invalid ledger stamp");
    return std::nullopt;
}
}
void write_ledger(ArchiveWriter& out,U32 tag,const LedgerState& state) {
    if (state.accounts.size()>UINT32_MAX || state.issued.size()>state.accounts.size() ||
        state.open.size()>UINT32_MAX) throw ArchiveError("ledger limit");
    const auto n=static_cast<U32>(state.accounts.size());
    const auto types=static_cast<U32>(state.issued.size());
    const auto count=static_cast<U32>(state.open.size());
    U32 legs=0;
    for (const auto& b:state.open) {
        if (b.legs.empty() || b.legs.size()>max_legs || b.legs.size()>UINT32_MAX-legs)
            throw ArchiveError("invalid booking size");
        legs+=static_cast<U32>(b.legs.size());
    }
    out.begin({tag,1,head_bytes+payload(n,types,count,legs)});
    out.integer(state.next);
    out.array<U32>(std::array{n,types,count,legs});
    optional_stamp(out,state.cursor);
    for (auto a:state.accounts) {
        out.integer(a.token);
        out.integer(a.stock);
        out.integer(a.capacity);
    }
    for (auto i:state.issued) {
        out.integer(i.token);
        out.integer(i.amount);
    }
    for (const auto& b:state.open) {
        out.integer(b.id);
        stamp(out,b.origin);
        optional_stamp(out,b.sent);
        out.integer<U32>(static_cast<U32>(b.legs.size()));
        for (auto x:b.legs) {
            out.integer(x.from);
            out.integer(x.to);
            out.integer(x.amount);
        }
    }
    out.end();
}
LedgerState read_ledger(ArchiveReader& in,U32 tag,LedgerLimits limits) {
    static_cast<void>(in.expect(tag));
    LedgerState data;
    data.next=in.integer<TicketId>();
    std::array<U32,4> dims;
    in.array<U32>(dims);
    auto [n,types,count,legs]=dims;
    data.cursor=optional_stamp(in);
    if (n>limits.accounts || types>n || count>limits.open || legs>limits.legs ||
        legs<count || legs>U64{count}*max_legs || in.remaining()!=payload(n,types,count,legs))
        throw ArchiveError("invalid ledger dimensions");
    data.accounts.resize(n);
    data.issued.resize(types);
    data.open.resize(count);
    for (auto& a:data.accounts) a={in.integer<U32>(),in.integer<U64>(),in.integer<U64>()};
    for (auto& i:data.issued) i={in.integer<U32>(),in.integer<U64>()};
    for (auto& b:data.open) {
        b.id=in.integer<TicketId>();
        b.origin=stamp(in);
        b.sent=optional_stamp(in);
        const auto length=in.integer<U32>();
        if (!length || length>max_legs || length>legs) throw ArchiveError("invalid booking size");
        legs-=length;
        b.legs.resize(length);
        for (auto& x:b.legs) x={in.integer<U32>(),in.integer<U32>(),in.integer<U64>()};
    }
    if (legs) throw ArchiveError("unexpected ledger transfers");
    in.end();
    return data;
}
} // namespace meridian
