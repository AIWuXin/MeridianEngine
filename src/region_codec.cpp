#include <meridian/codec.hpp>
#include <meridian/accrual.hpp>
#include <algorithm>

namespace meridian {
namespace {
using U32=std::uint32_t;
using U64=std::uint64_t;
constexpr std::size_t batch=1024;
void write_slots(ArchiveWriter& out,std::span<const Assignment> slots) {
    std::array<U32,batch*3> buffer;
    for (std::size_t i=0;i<slots.size();i+=batch) {
        auto count=std::min(slots.size()-i,batch);
        for (std::size_t j=0;j<count;++j) {
            const auto& a=slots[i+j];
            buffer[3*j]=a.generation;
            buffer[3*j+1]=a.group;
            buffer[3*j+2]=a.units;
        }
        out.array<U32>(std::span{buffer}.first(3*count));
    }
}
void read_slots(ArchiveReader& in,std::span<Assignment> slots) {
    std::array<U32,batch*3> buffer;
    for (std::size_t i=0;i<slots.size();i+=batch) {
        auto count=std::min(slots.size()-i,batch);
        in.array<U32>(std::span{buffer}.first(3*count));
        for (std::size_t j=0;j<count;++j)
            slots[i+j]={buffer[3*j],buffer[3*j+1],buffer[3*j+2]};
    }
}
}
void write_cadence(ArchiveWriter& out,U32 tag,const CadenceState& s) {
    if (s.slots.size()>UINT32_MAX) throw ArchiveError("too many subjects");
    out.begin({tag,1,8+16ULL*s.slots.size()});
    out.integer(s.now);
    for (auto slot:s.slots) {
        out.integer(slot.since);
        out.integer(slot.period);
        out.integer(slot.phase);
    }
    out.end();
}
CadenceState read_cadence(ArchiveReader& in,U32 tag,U32 max_subjects) {
    static_cast<void>(in.expect(tag));
    CadenceState s;
    s.now=in.integer<Tick>();
    if (in.remaining()%16 || in.remaining()/16>max_subjects)
        throw ArchiveError("invalid subject count");
    s.slots.resize(static_cast<std::size_t>(in.remaining()/16));
    for (auto& slot:s.slots) slot={in.integer<Tick>(),in.integer<U32>(),in.integer<U32>()};
    in.end();
    return s;
}
void write_membership(ArchiveWriter& out,U32 tag,const MembershipState& s) {
    if (s.slots.size()>UINT32_MAX) throw ArchiveError("too many assignments");
    out.begin({tag,1,4+12ULL*s.slots.size()});
    out.integer(s.groups);
    write_slots(out,s.slots);
    out.end();
}
MembershipState read_membership(ArchiveReader& in,U32 tag,U32 max_groups,U32 max_slots) {
    static_cast<void>(in.expect(tag));
    MembershipState s;
    s.groups=in.integer<U32>();
    if (s.groups>max_groups || in.remaining()%12 || in.remaining()/12>max_slots)
        throw ArchiveError("invalid assignment dimensions");
    s.slots.resize(static_cast<std::size_t>(in.remaining()/12));
    read_slots(in,s.slots);
    in.end();
    return s;
}

void Accrual::write(ArchiveWriter& out,U32 tag) const {
    freeze().write(out,tag);
}
void Accrual::Frozen::write(ArchiveWriter& out,U32 tag) const {
    out.begin({tag,1,16+20ULL*index_.extent()+8ULL*index_.groups()});
    out.integer(index_.groups());
    out.integer(index_.extent());
    out.integer(bound_);
    for (U32 p=0;p<index_.page_count();++p) write_slots(out,index_.page(p));
    out.array<U64>(sums_);
    for (U32 p=0;p<offsets_.pages();++p) out.array<U64>(offsets_.page(p));
    out.end();
}
Accrual Accrual::read(ArchiveReader& in,U32 tag,U32 max_groups,U32 max_slots) {
    static_cast<void>(in.expect(tag));
    Frozen s;
    const auto groups=in.integer<U32>();
    const auto rows=in.integer<U32>();
    s.bound_=in.integer<U64>();
    if (groups>max_groups || rows>max_slots || in.remaining()!=20ULL*rows+8ULL*groups)
        throw ArchiveError("invalid accrual dimensions");
    s.index_.groups_=groups;
    s.index_.slots_.grow(rows);
    for (U32 p=0;p<s.index_.page_count();++p) read_slots(in,s.index_.slots_.edit_page(p));
    s.sums_.resize(groups);
    s.offsets_.grow(rows);
    in.array<U64>(s.sums_);
    for (U32 p=0;p<s.offsets_.pages();++p) in.array<U64>(s.offsets_.edit_page(p));
    in.end();
    Accrual result;
    if (!result.install(std::move(s))) throw ArchiveError("invalid group accrual");
    return result;
}
} // namespace meridian
