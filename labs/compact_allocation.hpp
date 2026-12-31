#pragma once

#include "allocation.hpp"
#include "seat_block.hpp"
#include <limits>
#if defined(_M_X64)
#include <xmmintrin.h>
#endif

namespace lab::allocation {
// The optional four-choice experiment. The generic Matching solver accepts
// other shapes and priorities and is the independent oracle. The lab has
// exactly four distinct resources per applicant, at most 30 million rows,
// at most 30,000 destinations, and priorities in [0,31].
class Compact {
public:
    enum class Order {heap,blocks,simd,wide,packed,separate,detached,hot,partial};
    struct Decision {
        Proposal offer;
        U32 displaced;
        bool accepted;
    };
private:
    static constexpr U32 width=32,degree=8,limit=30'000'000;
    static constexpr U32 mask=(1u<<27)-1;
    static_assert(4*limit<=mask && limit/1000<65536);
    // The low two bits identify the committed choice number. An applicant
    // cannot offer twice to the same resource, so these two bits never
    // decide a tie between two occupants of a resource.
    static constexpr U32 token(U32 rank) noexcept {return rank&mask;}
    static constexpr U32 person(U32 rank) noexcept {return token(rank)>>2;}
    static constexpr U32 preference(U32 rank) noexcept {return rank&3u;}
    static void hint(const void* p) noexcept {
#if defined(_M_X64)
        _mm_prefetch(static_cast<const char*>(p),_MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(p,0,3);
#else
        static_cast<void>(p);
#endif
    }
    struct Options {
        std::unique_ptr<U32[]> words;
        meridian::Choice operator[](U32 index) const noexcept {
            const auto w=words[index];
            return {w&65535u,(w>>16)&31u};
        }
    };
    struct Input {
        std::vector<U32> capacity;
        Options choices;
    };
    static_assert(SeatBlock::heads*SeatBlock::width<=UINT16_MAX);
    struct Pool {U32 begin;std::uint16_t quota,used;U32 worst,group;};
    struct Offer {U32 resource,rank;};
    U32 n_;
    Order order_;
    Input input_;
    // count=0..4, plus bit 3 if the last proposal holds a seat.
    std::vector<std::uint8_t> state_;
    std::vector<Pool> pools_;
    std::unique_ptr<U32[]> ranks_;
    U32 seats_{},fresh_{},at_{},used_{},retry_{};
    // In the optional separate layout, all cutoffs are adjacent instead
    // of several KiB apart. Each leader row and leaf starts on a 64 B line.
    static constexpr U32 line=64/sizeof(U32),stride=(SeatBlock::heads+line-1)/line*line;
    U32 first_{};
    U32* front(U32 id) const noexcept {return ranks_.get()+first_+id*stride;}
    std::array<U32,width> queue_{};
    std::array<Offer,width> offers_{};
    MatchStats totals_{};

    // The packed and separate variants store application state in the free
    // high byte of the first choice. Proposals can then prefetch both the
    // displaced resident's state and the retry using the same address.
    // The original 16-bit resource and 5-bit priority never change.
    const void* state_address(U32 i) const noexcept {
        if (order_>=Order::packed) return input_.choices.words.get()+4*i;
        return state_.data()+i;
    }
    U32 state(U32 i) const {
        if (i>=n_) throw std::out_of_range("applicant");
        if (order_>=Order::packed) return input_.choices.words[4*i]>>24;
        return state_[i];
    }
    void record(U32 i,U32 code) noexcept {
        if (order_>=Order::packed) {
            auto& word=input_.choices.words[4*i];
            word=(word&0x00ffffffu)|(code<<24);
        } else state_[i]=static_cast<std::uint8_t>(code);
    }

    void build(bool scattered,Executor& workers) {
        const auto m=n_/1000;
        input_.capacity.resize(m);
        pools_.resize(m);
        const bool separate=order_>=Order::separate;
        if (separate) seats_=m*stride;
        for (U32 r=0;r<m;++r) {
            const auto size=quotas[r%4];
            input_.capacity[r]=size;
            require(size && size<=SeatBlock::heads*SeatBlock::width,"unsupported seat count");
            pools_[r]={seats_,static_cast<std::uint16_t>(size),0,0,0};
            seats_+=order_==Order::heap?size:SeatBlock::storage(size)-(separate?SeatBlock::heads:0);
        }
        if (separate) seats_+=line-1;
        ranks_.reset(order_==Order::heap?new U32[seats_]:new U32[seats_]{});
        if (separate) {
            const auto offset=static_cast<U32>(reinterpret_cast<std::uintptr_t>(ranks_.get())%64);
            first_=static_cast<U32>(((64-offset)%64)/sizeof(U32));
            for (auto& p:pools_) p.begin+=first_;
        }
        input_.choices.words.reset(new U32[4*n_]);
        generate(scattered,workers);
        if (order_<Order::packed) state_.resize(n_);
        totals_.pending=n_;
    }
    template<U32 fixed_quarter=0>
    void generate_rows(bool scattered,Executor& workers) {
        const auto m=n_/1000,quarter=m/4;
        // Produce and validate every preference, not just the accepted ones.
        // One disjoint range per job, no shared interest counters required.
        workers.run(n_,8192,[&](U32,Range rows) {
            auto* words=input_.choices.words.get();
            for (auto i=rows.begin;i<rows.end;++i) {
                const auto shift=static_cast<U32>(draw(4242,i,0,0))&3u;
                std::array<U32,4> row{};
                for (U32 j=0;j<4;++j) {
                    const auto value=draw(4242,i,j,1);
                    const auto group=(shift+j)&3u;
                    const U32 size=fixed_quarter?fixed_quarter:quarter;
                    const auto r=scattered?group*size+static_cast<U32>(value%size):i/4000*4+group;
                    row[j]=r|(static_cast<U32>((value>>40)&31)<<16);
                    require(r<m,"invalid compact destination");
                }
                for (U32 j=1;j<4;++j) for (U32 k=0;k<j;++k)
                    require(((row[j]^row[k])&65535u)!=0,"duplicate compact destination");
                std::copy(row.begin(),row.end(),words+i*4);
            }
        });
    }
    void generate(bool scattered,Executor& workers) {
        // Specialize only a divisor, never the random draws or assignments.
        // This lets the compiler use an exact reciprocal for a fixed shape.
        if (order_>=Order::detached && n_==limit) generate_rows<limit/4000>(scattered,workers);
        else generate_rows(scattered,workers);
    }
    // Matching consumes retries before new rows, in exactly this window
    // size. A budget may stop in the middle. Lookahead fetches no decision.
    template<Order order> void gather() noexcept {
        at_=0;
        used_=retry_;
        retry_=0;
        const auto fresh_count=std::min(width-used_,n_-fresh_);
        auto load=[this](U32 j,U32 index) {
            const auto word=input_.choices.words[index];
            offers_[j]={word&65535u,((word&0x1f0000u)<<11)|index};
            // An immutable address hint. Read the actual pool state
            // again in proposal order, including repeated resources.
            if constexpr (order>=Order::hot) hint(&pools_[word&65535u]);
        };
        for (U32 j=0;j<used_;++j) load(j,queue_[j]);
        for (U32 j=0;j<fresh_count;++j) load(used_+j,4*(fresh_+j));
        fresh_+=fresh_count;
        used_+=fresh_count;
        for (U32 j=0;j<used_;++j) {
            const auto& o=offers_[j];
            const auto& p=pools_[o.resource];
            const auto* base=ranks_.get()+p.begin;
            if constexpr (order>=Order::separate) {
                auto* heads=front(o.resource);
                if (p.used<p.quota) {
                    if constexpr (order<Order::partial) hint(heads+p.used/SeatBlock::width);
                    hint(base+p.used);
                } else if (o.rank<p.worst) {
                    hint(heads);
                    if (p.quota>16*SeatBlock::width) hint(heads+16);
                    if (p.quota>32*SeatBlock::width) hint(heads+32);
                    const auto* leaf=base+p.group*SeatBlock::width;
                    hint(leaf);
                    hint(leaf+16);
                    hint(state_address(person(p.worst)));
                }
            } else if constexpr (order!=Order::heap) {
                if (p.used<p.quota) {
                    hint(base+p.used/SeatBlock::width);
                    hint(base+SeatBlock::heads+p.used);
                } else if (o.rank<p.worst) {
                    hint(base);
                    hint(base+16);
                    hint(base+32);
                    const auto* leaf=base+SeatBlock::heads+p.group*SeatBlock::width;
                    hint(leaf);
                    hint(leaf+16);
                    hint(state_address(person(p.worst)));
                }
            } else if (p.used<p.quota) {
                hint(base+p.used);
                if (p.used) hint(base+(p.used-1)/degree);
            } else if (o.rank<p.worst) {
                hint(base);
                hint(base+degree);
                hint(state_address(person(p.worst)));
            }
        }
    }
    void give_back(U32 rank) noexcept {
        const auto number=preference(rank)+1;
        record(person(rank),number);
        if (number<4) {
            const auto next=token(rank)+1;
            queue_[retry_++]=next;
            hint(input_.choices.words.get()+next);
        }
    }
    template<Order order> void propose(Offer item) noexcept {
        const auto rank=item.rank;
        auto& p=pools_[item.resource];
        auto* base=ranks_.get()+p.begin;
        if constexpr (order!=Order::heap) {
            if (p.used<p.quota) {
                if constexpr (order>=Order::separate) {
                    auto* heads=front(item.resource);
                    if constexpr (order==Order::partial) {
                        // No caller can observe a cutoff until this resource
                        // fills. Hold the open leaf's maximum in the pool,
                        // emitting each immutable head once. The other ranks
                        // stay in the same slots as in SeatBlock::insert.
                        const auto index=p.used/SeatBlock::width;
                        const auto slot=p.used%SeatBlock::width;
                        const auto at=p.used++;
                        if (!slot) p.worst=rank;
                        else {
                            base[at]=std::min(p.worst,rank);
                            p.worst=std::max(p.worst,rank);
                        }
                        if (slot+1==SeatBlock::width || p.used==p.quota) {
                            heads[index]=p.worst;
                            if (p.used==p.quota) {
                                const auto* last=std::max_element(heads,heads+index+1);
                                p.worst=*last;
                                p.group=static_cast<U32>(last-heads);
                            }
                        }
                    } else SeatBlock::insert(heads,base,p.used++,rank,p.worst,p.group);
                    if constexpr (order==Order::detached) {
                        if (p.used==p.quota) heads[p.group]=0;
                    }
                } else SeatBlock::insert(base,base+SeatBlock::heads,p.used++,rank,p.worst,p.group);
                ++totals_.assigned;
            } else if (rank<p.worst) {
                give_back(p.worst);
#if defined(MERIDIAN_SEAT_AVX2)
                if constexpr (order==Order::detached)
                    SeatBlock::replace_detached(front(item.resource),base+p.group*SeatBlock::width,
                                                p.quota,rank,p.worst,p.group);
                else if constexpr (order>=Order::separate)
                    SeatBlock::replace_separate(front(item.resource),base+p.group*SeatBlock::width,
                                                p.quota,rank,p.worst,p.group);
                else if constexpr (order==Order::wide) SeatBlock::replace_wide(base,rank,p.worst,p.group);
                else
#endif
                    SeatBlock::replace<order==Order::simd>(base,rank,p.worst,p.group);
                ++totals_.displacements;
            } else {
                give_back(rank);
                return;
            }
        } else if (p.used<p.quota) {
            U32 child=p.used++;
            while (child) {
                const U32 parent=(child-1)/degree;
                if (base[parent]>rank) break;
                base[child]=base[parent];
                child=parent;
            }
            base[child]=rank;
            if (p.used==p.quota) p.worst=base[0];
            ++totals_.assigned;
        } else if (rank<p.worst) {
            give_back(p.worst);
            U32 root=0;
            while (root*degree+1<p.used) {
                U32 child=root*degree+1;
                const auto end=std::min<U32>(p.used,child+degree);
                for (auto i=child+1;i<end;++i)
                    if (base[i]>base[child]) child=i;
                if (rank>base[child]) break;
                base[root]=base[child];
                root=child;
            }
            base[root]=rank;
            p.worst=base[0];
            ++totals_.displacements;
        } else {
            give_back(rank);
            return;
        }
        record(person(rank),8+preference(rank)+1);
    }
    template<Order order,bool trace> U32 run(U32 budget,Decision* journal) noexcept {
        const auto before=totals_.proposals;
        while (budget && (at_<used_ || retry_ || fresh_<n_)) {
            if (at_==used_) gather<order>();
            const auto count=std::min(budget,used_-at_);
            const auto end=at_+count;
            for (auto i=at_;i<end;++i) {
                const auto item=offers_[i];
                if constexpr (trace) {
                    const auto id=person(item.rank);
                    const auto prior=person(pools_[item.resource].worst);
                    const auto displaced=totals_.displacements;
                    propose<order>(item);
                    *journal++={{id,preference(item.rank),{item.resource,item.rank>>27}},
                                displaced!=totals_.displacements?prior:unmatched,(state(id)&8u)!=0};
                } else propose<order>(item);
            }
            at_=end;
            budget-=count;
            totals_.proposals+=count;
        }
        totals_.pending=n_-fresh_+used_-at_+retry_;
        return totals_.proposals-before;
    }
public:
    explicit Compact(U32 n,bool scattered,Executor& workers,Order order=Order::heap):n_(n),order_(order) {
        require(n && n<=limit && !(n%4000),"unsupported compact allocation");
        if (order_>=Order::separate && !SeatBlock::wide()) order_=Order::packed;
        build(scattered,workers);
    }
    // Only for a plan that has already been delivered and has no external
    // readers. The shape, quotas and layout are immutable. All four words
    // per person, including the packed state byte, are overwritten. Never
    // reuse a computed preference, previous cutoff or a pending proposal.
    void restart(bool scattered,Executor& workers) {
        require(finished() && order_>=Order::packed && ranks_ && input_.choices.words,
                "cannot recycle this allocation");
        totals_={};
        totals_.pending=n_;
        fresh_=at_=used_=retry_=0;
        queue_={};
        offers_={};
        for (auto& p:pools_) p.worst=p.group=p.used=0;
        std::fill_n(ranks_.get(),seats_,0u);
        generate(scattered,workers);
    }
private:
    template<bool trace> U32 dispatch(U32 budget,Decision* journal) noexcept {
        if (order_==Order::heap) return run<Order::heap,trace>(budget,journal);
#if defined(MERIDIAN_SEAT_AVX2)
        if (order_==Order::partial) return run<Order::partial,trace>(budget,journal);
        if (order_==Order::hot) return run<Order::hot,trace>(budget,journal);
        if (order_==Order::detached) return run<Order::detached,trace>(budget,journal);
        if (order_==Order::separate) return run<Order::separate,trace>(budget,journal);
        if (order_>=Order::wide && SeatBlock::wide()) return run<Order::wide,trace>(budget,journal);
#endif
        if (order_==Order::blocks || !SeatBlock::vectorized()) return run<Order::blocks,trace>(budget,journal);
        return run<Order::simd,trace>(budget,journal);
    }
public:
    U32 advance(U32 budget=UINT32_MAX) noexcept {
        return dispatch<false>(budget,nullptr);
    }
    U32 advance_logged(std::span<Decision> out) {
        require(out.size()<=UINT32_MAX,"decision log too large");
        return dispatch<true>(static_cast<U32>(out.size()),out.data());
    }
    struct Application { U32 id,choice,resource,priority; };
    Application last() const {
        require(at_,"no committed application");
        const auto& o=offers_[at_-1];
        return {person(o.rank),preference(o.rank),o.resource,o.rank>>27};
    }
    const Input& input() const noexcept {return input_;}
    U32 tried(U32 i) const {return state(i)&7u;}
    U32 filled(U32 r) const {return pools_.at(r).used;}
    MatchStats stats() const noexcept {return totals_;}
    bool finished() const noexcept {return !totals_.pending;}
    std::optional<Standing> cutoff(U32 r) const {
        const auto& p=pools_.at(r);
        if (p.used<p.quota) return std::nullopt;
        return Standing{person(p.worst),p.worst>>27};
    }
    struct Results {
        const Compact& source;
        U32 size() const noexcept {return source.n_;}
        U32 operator[](U32 i) const {
            const auto code=source.state(i);
            return code&8u?source.input_.choices[4*i+(code&7u)-1].resource:unmatched;
        }
    };
    Results assignments() const noexcept {return {*this};}
    U64 storage_bytes() const noexcept {
        return sizeof(*this)+(U64{4}*n_+seats_+input_.capacity.capacity())*sizeof(U32)
            +state_.capacity()+pools_.capacity()*sizeof(Pool);
    }
};
} // namespace lab::allocation
