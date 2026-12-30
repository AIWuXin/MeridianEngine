#pragma once

// Optional bridge. Include this header and link both Core and Planet when
// persisting a service queue. Neither library links the other.
#include <meridian/access_flow.hpp>
#include <meridian/archive.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>

namespace meridian {
struct AccessFlowLimits {
    std::uint32_t cells=1'048'576;
    std::uint32_t slots=1'000'000;
    std::uint32_t active=1'000'000;
};

namespace detail {
inline constexpr std::uint32_t access_columns=1024;
constexpr std::uint64_t access_payload(std::uint64_t cells,std::uint64_t visits) noexcept {
    // Fixed header, effort and capacity columns, one terminal bit per cell,
    // three indices, one stage and five 64-bit clocks per active slot.
    return 28+8*cells+(cells+7)/8+53*visits;
}
}

// Supply snapshot() from a single writer. Grid geometry and current quotas
// are authoritative. Routing labels, queue links and delivery wheels are
// reconstructed. The local clock may differ from the outer archive tick.
inline void write_access_flow(ArchiveWriter& out,std::uint32_t tag,
                              const planet::AccessFlowState& s) {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    using Byte=std::uint8_t;
    using planet::Visit;
    constexpr auto block=detail::access_columns;
    const auto cells=s.grid.size();
    if (s.cells.size()!=cells || s.quota.size()!=cells || s.visits.size()>s.slots ||
        s.now==UINT64_MAX) throw ArchiveError("invalid access dimensions");
    U32 prior=UINT32_MAX;
    for (const auto& v:s.visits) {
        if (v.id>=s.slots || (prior!=UINT32_MAX && prior>=v.id) ||
            v.cell>=cells || (v.to!=planet::no_cell && v.to>=cells) ||
            v.stage>planet::VisitStage::moving) throw ArchiveError("invalid access visit");
        prior=v.id;
    }
    const auto count=static_cast<U32>(s.visits.size());
    const auto kind=s.grid.spherical()?static_cast<U32>(std::countr_zero(s.grid.width())):255u;
    out.begin({tag,1,detail::access_payload(cells,count)});
    out.array<U32>(std::array{kind,s.grid.width(),s.grid.height(),s.slots,count});
    out.integer(s.now);
    std::array<U32,block> words{};
    std::array<U64,block> times{};
    std::array<Byte,block> flags{};
    for (U32 first=0;first<cells;) {
        const U32 n=std::min(block,cells-first);
        const auto bytes=(n+7)/8;
        std::fill_n(flags.begin(),bytes,Byte{});
        for (U32 i=0;i<n;++i) {
            const auto& c=s.cells[first+i];
            words[i]=c.effort;
            if (c.terminal) flags[i/8]|=static_cast<Byte>(1u<<(i%8));
        }
        out.array<U32>(std::span{words}.first(n));
        out.array<U32>(std::span{s.quota}.subspan(first,n));
        out.array<Byte>(std::span{flags}.first(bytes));
        first+=n;
    }
    for (U32 first=0;first<count;) {
        const U32 n=std::min(block,count-first);
        for (const auto member:{&Visit::id,&Visit::cell,&Visit::to}) {
            for (U32 i=0;i<n;++i) words[i]=s.visits[first+i].*member;
            out.array<U32>(std::span{words}.first(n));
        }
        for (U32 i=0;i<n;++i) flags[i]=static_cast<Byte>(s.visits[first+i].stage);
        out.array<Byte>(std::span{flags}.first(n));
        for (const auto member:{&Visit::start,&Visit::ready,&Visit::entered,&Visit::due,&Visit::waited}) {
            for (U32 i=0;i<n;++i) times[i]=s.visits[first+i].*member;
            out.array<U64>(std::span{times}.first(n));
        }
        first+=n;
    }
    out.end();
}

// Returns a standalone candidate. The host must also validate world identity,
// slot bindings and global totals, then finish the container before publishing.
[[nodiscard]] inline planet::AccessFlow read_access_flow(ArchiveReader& in,std::uint32_t tag,
                                                          AccessFlowLimits limits={}) {
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    using Byte=std::uint8_t;
    using planet::Visit;
    constexpr auto block=detail::access_columns;
    const auto chunk=in.expect(tag);
    if (chunk.bytes<28) throw ArchiveError("short access header");
    std::array<U32,5> head{};
    in.array<U32>(head);
    const auto [kind,w,h,slots,count]=head;
    const auto now=in.integer<U64>();
    // Check the encoded shape before multiplying or narrowing a sphere level.
    if ((kind==255 && (!w || !h || U64{w}*h>=planet::no_cell)) ||
        (kind!=255 && (kind>14 || w!=(1u<<kind) || h!=w)) ||
        slots>limits.slots || count>slots || count>limits.active || now==UINT64_MAX)
        throw ArchiveError("invalid access header");
    const auto grid=kind==255?planet::Lattice::rectangle(w,h):
        planet::Lattice::globe(static_cast<Byte>(kind));
    const auto cells=grid.size();
    if (cells>limits.cells || chunk.bytes!=detail::access_payload(cells,count))
        throw ArchiveError("invalid access payload size");
    planet::AccessFlowState s{grid,slots,now,{},{},{}};
    s.cells.resize(cells);
    s.quota.resize(cells);
    std::array<U32,block> words{};
    std::array<U64,block> times{};
    std::array<Byte,block> flags{};
    for (U32 first=0;first<cells;) {
        const auto n=std::min(block,cells-first);
        const auto bytes=(n+7)/8;
        in.array<U32>(std::span{words}.first(n));
        in.array<U32>(std::span{s.quota}.subspan(first,n));
        in.array<Byte>(std::span{flags}.first(bytes));
        if (n%8 && (flags[bytes-1]>>(n%8))) throw ArchiveError("nonzero access padding");
        for (U32 i=0;i<n;++i)
            s.cells[first+i]={words[i],bool(flags[i/8]&(1u<<(i%8)))};
        first+=n;
    }
    s.visits.resize(count);
    for (U32 first=0;first<count;) {
        const auto n=std::min(block,count-first);
        for (const auto member:{&Visit::id,&Visit::cell,&Visit::to}) {
            in.array<U32>(std::span{words}.first(n));
            for (U32 i=0;i<n;++i) s.visits[first+i].*member=words[i];
        }
        in.array<Byte>(std::span{flags}.first(n));
        for (U32 i=0;i<n;++i) {
            if (flags[i]>static_cast<Byte>(planet::VisitStage::moving))
                throw ArchiveError("unknown access stage");
            s.visits[first+i].stage=static_cast<planet::VisitStage>(flags[i]);
        }
        for (const auto member:{&Visit::start,&Visit::ready,&Visit::entered,&Visit::due,&Visit::waited}) {
            in.array<U64>(std::span{times}.first(n));
            for (U32 i=0;i<n;++i) s.visits[first+i].*member=times[i];
        }
        first+=n;
    }
    in.end();
    try {
        return planet::AccessFlow(std::move(s));
    } catch (const std::invalid_argument&) {
        throw ArchiveError("inconsistent access flow");
    }
}
} // namespace meridian
