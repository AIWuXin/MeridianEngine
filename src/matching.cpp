#include <meridian/matching.hpp>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>
#if defined(_M_X64)
#include <xmmintrin.h>
#endif

namespace meridian {
using U32=std::uint32_t;
struct Matching::Impl {
    struct Pool {
        U32 interest=0,begin=0,used=unmatched;
        std::uint64_t cutoff{};
    };
    MatchInput input;
    MatchStats counters{};
    std::vector<Pool> pools;
    // The next preference offset is also the end of the applicant's
    // immutable proposed prefix. For an incumbent, its last offer is live.
    std::vector<U32> next,held;
    // Only sparse inputs need an explicit list of nonempty rows. At most
    // one displaced applicant per processed member can enter the next batch.
    static constexpr U32 width=32;
    std::vector<U32> sparse;
    U32 first=0,ready=0,position=0,used=0,retry=0;
    std::array<U32,width> row{},again{};
    std::array<Choice,width> offer{};
    // Keep the resource-side priority in the heap. Looking up the
    // incumbent's last preference on every comparison would require two
    // dependent random accesses into potentially planet-sized tables.
    using Rank=std::uint64_t;
    static constexpr U32 fanout=8;
    std::vector<Rank> heap;

    explicit Impl(MatchInput data):input(std::move(data)) {
        const auto& rows=input.offsets;
        const auto& options=input.choices;
        if (rows.empty() || rows.size()-1>UINT32_MAX || options.size()>UINT32_MAX ||
            input.capacity.size()>UINT32_MAX || rows.front()!=0 || rows.back()!=options.size())
            throw std::invalid_argument("invalid matching dimensions");
        const auto n=static_cast<U32>(rows.size()-1);
        pools.resize(input.capacity.size());
        for (U32 i=0;i<n;++i) {
            if (rows[i]>rows[i+1] || rows[i+1]>options.size())
                throw std::invalid_argument("invalid matching offsets");
            for (U32 j=rows[i];j<rows[i+1];++j) {
                const auto resource=options[j].resource;
                if (resource>=pools.size()) throw std::invalid_argument("unknown resource");
                auto& pool=pools[resource];
                // Reuse the empty heap size as a per-row duplicate stamp.
                if (pool.used==i) throw std::invalid_argument("repeated resource");
                pool.used=i;
                ++pool.interest;
            }
        }
        next.resize(n);
        held.resize(n);
        U32 nonempty=0;
        for (U32 i=0;i<n;++i) nonempty+=rows[i]!=rows[i+1];
        ready=nonempty;
        if (nonempty<n) {
            sparse.reserve(nonempty);
            for (U32 i=0;i<n;++i) if (rows[i]!=rows[i+1]) sparse.push_back(i);
        }
        reset(input.capacity);
    }

    void reset(std::span<const U32> cap) {
        if (cap.size()!=pools.size()) throw std::invalid_argument("wrong capacity count");
        // Do not allocate in proportion to untrusted nominal capacities.
        // Sum of the clamped quotas is bounded by the number of choices.
        U32 space=0;
        for (U32 i=0;i<pools.size();++i) space+=std::min(cap[i],pools[i].interest);
        heap.resize(space);
        if (cap.data()!=input.capacity.data())
            std::copy(cap.begin(),cap.end(),input.capacity.begin());
        U32 offset=0;
        for (U32 i=0;i<pools.size();++i) {
            auto& pool=pools[i];
            pool.begin=offset;
            pool.used=0;
            offset+=std::min(input.capacity[i],pool.interest);
        }
        first=position=used=retry=0;
        std::fill(held.begin(),held.end(),unmatched);
        std::copy_n(input.offsets.begin(),next.size(),next.begin());
        counters={0,0,0,ready};
    }

    static void hint(const void* p) noexcept {
#if defined(_M_X64)
        _mm_prefetch(static_cast<const char*>(p),_MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(p,0,3);
#else
        static_cast<void>(p);
#endif
    }

    // A fixed-size window keeps independent memory reads together. The
    // boundary is independent of the caller's budget. Only offers that
    // have actually been processed affect the visible state or counters.
    void gather() noexcept {
        position=0;
        used=retry;
        for (U32 i=0;i<retry;++i) row[i]=again[i];
        retry=0;
        while (used<width && first<ready) {
            row[used++]=sparse.empty()?first:sparse[first];
            ++first;
        }
        for (U32 i=0;i<used;++i) offer[i]=input.choices[next[row[i]]];
        if (heap.size()<1'000'000) return;
        // These are hints on valid addresses only. No future decision is
        // assumed. Entries may still be displaced earlier in this window.
        for (U32 j=0;j<used;++j) {
            const auto c=offer[j];
            const auto& pool=pools[c.resource];
            const auto cap=input.capacity[c.resource];
            if (!cap) continue;
            const auto* base=heap.data()+pool.begin;
            if (pool.used<cap) {
                hint(base+pool.used);
                if (pool.used) hint(base+(pool.used-1)/fanout);
            } else if (((Rank{c.priority}<<32)|row[j])<pool.cutoff) {
                const auto i=static_cast<U32>(pool.cutoff);
                hint(base);
                hint(next.data()+i);
                hint(held.data()+i);
                hint(input.offsets.data()+i+1);
            }
        }
    }
    U32 run(U32 budget) noexcept {
        const auto start=counters.proposals;
        // The maximum (priority, applicant) is the least preferred holder.
        while (budget && (position<used || retry || first<ready)) {
            if (position==used) gather();
            --budget;
            ++counters.proposals;
            auto i=row[position];
            const auto choice=offer[position++];
            ++next[i];
            const auto r=choice.resource;
            const auto rank=(Rank{choice.priority}<<32)|i;
            auto& pool=pools[r];
            if (const auto quota=input.capacity[r]) {
                auto* base=heap.data()+pool.begin;
                if (pool.used<quota) {
                    auto at=pool.used++;
                    while (at) {
                        const auto parent=(at-1)/fanout;
                        if (base[parent]>=rank) break;
                        base[at]=base[parent];
                        at=parent;
                    }
                    base[at]=rank;
                    if (pool.used==quota) pool.cutoff=base[0];
                    held[i]=r;
                    ++counters.assigned;
                    continue;
                }
                if (rank<pool.cutoff) {
                    held[i]=r;
                    i=static_cast<U32>(pool.cutoff);
                    held[i]=unmatched;
                    // Replace the cutoff in one descent through the heap.
                    U32 at=0;
                    while (pool.used>1 && at<=(pool.used-2)/fanout) {
                        auto child=fanout*at+1;
                        const auto end=child+std::min(fanout,pool.used-child);
                        for (auto probe=child+1;probe<end;++probe)
                            if (base[probe]>base[child]) child=probe;
                        if (rank>=base[child]) break;
                        base[at]=base[child];
                        at=child;
                    }
                    base[at]=rank;
                    pool.cutoff=base[0];
                    ++counters.displacements;
                }
            }
            // Rejected proposal or displaced holder. The only applicant
            // whose priority may now change is no longer in any heap.
            if (next[i]!=input.offsets[i+1]) again[retry++]=i;
        }
        counters.pending=(ready-first)+(used-position)+retry;
        return counters.proposals-start;
    }
};

Matching::Matching(MatchInput data):p_(std::make_unique<Impl>(std::move(data))) {}
Matching::~Matching()=default;
Matching::Matching(Matching&&) noexcept=default;
Matching& Matching::operator=(Matching&&) noexcept=default;
U32 Matching::advance(U32 budget) noexcept { return p_->run(budget); }
bool Matching::finished() const noexcept { return !p_->counters.pending; }
MatchStats Matching::stats() const noexcept { return p_->counters; }
std::optional<Proposal> Matching::last_proposal() const noexcept {
    if (!p_->position) return std::nullopt;
    const auto j=p_->position-1,i=p_->row[j];
    return Proposal{i,p_->next[i]-p_->input.offsets[i]-1,p_->offer[j]};
}
const MatchInput& Matching::input() const noexcept { return p_->input; }
std::span<const U32> Matching::assignments() const noexcept { return p_->held; }
U32 Matching::tried(U32 i) const { return p_->next.at(i)-p_->input.offsets.at(i); }
U32 Matching::filled(U32 r) const { return p_->pools.at(r).used; }
std::optional<Standing> Matching::cutoff(U32 r) const {
    const auto& pool=p_->pools.at(r);
    if (!pool.used || pool.used<p_->input.capacity[r]) return std::nullopt;
    const auto rank=p_->heap[pool.begin];
    return Standing{static_cast<U32>(rank),static_cast<U32>(rank>>32)};
}
void Matching::restart(std::span<const U32> capacity) { p_->reset(capacity); }
std::uint64_t Matching::storage_bytes() const noexcept {
    return sizeof(Impl)+p_->pools.capacity()*sizeof(Impl::Pool)+
        p_->input.choices.capacity()*sizeof(Choice)+sizeof(U32)*(p_->next.capacity()+
        p_->held.capacity()+p_->sparse.capacity()+2*p_->heap.capacity()+
        p_->input.capacity.capacity()+p_->input.offsets.capacity());
}
} // namespace meridian
