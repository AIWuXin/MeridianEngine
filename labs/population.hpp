#pragma once

// Synthetic account traffic, confined to the lab. 4 rows / group,
// 32 + 48 payload bytes respectively. Each page covers the same families.
#include "metrics.hpp"
#include <meridian/executor.hpp>
#include <meridian/paged_table.hpp>
#include <array>
#include <cstdint>
#include <vector>

namespace lab {
using namespace meridian;
using U64 = std::uint64_t;
using U32 = std::uint32_t;
using U16 = std::uint16_t;

struct Population {
    static constexpr U32 period = 6000;
    static constexpr U64 seed = 0x1badf00d;
    static constexpr U32 block = 1024;
    using Rows = PagedTable<block*4,U64,U32,U32,U32,U32,U16,U16,U16,U16>;
    using Groups = PagedTable<block,U64,U64,U64,U64,U64,U64>;
    Rows rows;
    Groups groups;

    struct Delta {
        std::array<U16, 4> levels;
        U32 transfer;
        U64 signal;
    };
    std::vector<Delta> staging;

    void initialize(U32 n, Executor& pool) {
        require(n && !(n % 4), "row count must be a positive multiple of 4");
        require(!rows.size(), "already initialized");
        rows.append(n);
        groups.append(n / 4);
        pool.run(groups.page_count(), 4, [&](U32, Range range) {
            for (U32 page = range.begin; page < range.end; ++page) {
                auto g=groups.edit(page);
                auto r=rows.edit(page);
                for (U32 j=0;j<g.size();++j) {
                    const auto global=g.first()+j;
                    const U64 key=draw(seed,global,0,0);
                    g.column<0>()[j]=1'000'000+(key&4095);
                    g.column<2>()[j]=key;
                    g.column<3>()[j]=global/250;
                    for (U32 i=4*j;i<4*j+4;++i) {
                        const U64 id=r.handle(i).value();
                        const U64 x=draw(seed,id,1,0);
                        r.column<0>()[i]=id;
                        r.column<1>()[i]=global;
                        r.column<2>()[i]=static_cast<U32>((x>>16)%50'000);
                        r.column<3>()[i]=global/250;
                        r.column<4>()[i]=static_cast<U32>(x>>32);
                        r.column<5>()[i]=static_cast<U16>(x&63);
                        r.column<6>()[i]=static_cast<U16>((x>>6)&255);
                        r.column<7>()[i]=static_cast<U16>(500+x%500);
                    }
                }
            }
        });
    }

    bool contiguous=false;
    // One closed write set per family. No other family reads these
    // balances or signals. Acquire ALL page writers before the first
    // store so a COW allocation failure cannot expose a partial batch.
    void contiguous_step(Tick tick,Range work) {
        if (!work.size()) return;
        struct Target {Groups::View<true> group;Rows::View<true> members;};
        const auto first=work.begin/block,last=(work.end-1)/block;
        std::vector<Target> pages;
        pages.reserve(last-first+1);
        for (auto p=first;p<=last;++p) pages.push_back({groups.edit(p),rows.edit(p)});
        const auto day=tick/period;
        for (auto [g,r]:pages) {
            const auto begin=std::max(g.first(),work.begin)-g.first();
            const auto end=std::min(g.first()+g.size(),work.end)-g.first();
            auto balances=g.column<0>();
            auto totals=g.column<1>();
            auto signals=g.column<2>();
            auto visits=g.column<4>();
            auto at=g.column<5>();
            auto level=r.column<7>();
            const auto identity=r.column<0>();
            const auto address=r.column<2>();
            const auto influence=r.column<6>();
            for (U32 j=begin;j<end;++j) {
                const U32 start=4*j;
                U64 signal=signals[j];
                U32 transfer=0;
                for (U32 k=0;k<4;++k) {
                    const U32 i=start+k;
                    const auto noise=draw(seed,identity[i],2,day);
                    const auto y=(3u*level[i]+static_cast<U32>(noise&1023u)+influence[i])/4;
                    level[i]=static_cast<U16>(y);
                    signal=mix64(signal+y+address[i]);
                    transfer+=1+y%8;
                }
                const auto amount=std::min<U64>(transfer,balances[j]);
                balances[j]-=amount;
                totals[j]+=amount;
                signals[j]=signal;
                ++visits[j];
                at[j]=tick;
            }
        }
    }

    // Read the previous state into disjoint output ranges. Commit in order.
    void step(Tick tick, Executor& pool) {
        const auto work=periodic_slice(groups.extent(),tick,period);
        if (contiguous) return contiguous_step(tick,work);
        const auto day=tick/period;
        staging.resize(work.size());
        auto produce=[&](U32,Range part) {
            U32 offset=work.begin+part.begin;
            while (offset<work.begin+part.end) {
                const auto g=groups.page(offset/block);
                const auto r=rows.page(offset/block);
                const auto end=std::min(work.begin+part.end,g.first()+g.size());
                for (;offset<end;++offset) {
                    const auto j=offset-g.first();
                    auto& d=staging[offset-work.begin];
                    d.transfer=0;
                    d.signal=g.column<2>()[j];
                    for (U32 k=0;k<4;++k) {
                        const U32 i=j*4+k;
                        const auto noise=draw(seed,r.column<0>()[i],2,day);
                        const auto x=r.column<7>()[i];
                        const auto y=(3u*x+(noise&1023u)+r.column<6>()[i])/4;
                        d.levels[k]=static_cast<U16>(y);
                        d.transfer+=1+static_cast<U32>(y%8);
                        d.signal=mix64(d.signal+y+r.column<2>()[i]);
                    }
                }
            }
        };
        // Thousands of short jobs have higher wake-up cost than local work.
        pool.run(work.size(),2048,produce);
        // Detach the whole write range before mutating any account.
        if (!work.size()) return;
        for (U32 p=work.begin/block;p<=(work.end-1)/block;++p) {
            static_cast<void>(groups.edit(p));
            static_cast<void>(rows.edit(p));
        }
        U32 offset=work.begin;
        while (offset<work.end) {
            auto g=groups.edit(offset/block);
            auto r=rows.edit(offset/block);
            const auto end=std::min(work.end,g.first()+g.size());
            for (;offset<end;++offset) {
                const auto j=offset-g.first();
                const auto& d=staging[offset-work.begin];
                const auto amount=std::min<U64>(d.transfer,g.column<0>()[j]);
                g.column<0>()[j]-=amount;
                g.column<1>()[j]+=amount;
                g.column<2>()[j]=d.signal;
                g.column<4>()[j]+=1;
                g.column<5>()[j]=tick;
                for (U32 k=0;k<4;++k) r.column<7>()[4*j+k]=d.levels[k];
            }
        }
    }

    // Verify a partial day without replaying the prefix. A stored account
    // cannot acquire a second update by wrapping a corrupt visit count.
    // The caller has already bounded the horizon and checked table extents.
    void validate(Tick now) const {
        const auto cut=periodic_slice(groups.size(),now,period).begin;
        for (U32 page=0;page<groups.page_count();++page) {
            const auto g=groups.page(page);
            const auto r=rows.page(page);
            for (U32 j=0;j<g.size();++j) {
                const auto family=g.first()+j;
                const auto key=draw(seed,family,0,0);
                const auto balance=1'000'000+(key&4095);
                const auto visits=now/period+(family<cut);
                const auto phase=((U64{family}+1)*period-1)/groups.size();
                const auto last=visits?(visits-1)*period+phase:0;
                const auto paid=g.column<1>()[j];
                require(g.handle(j).generation==1 && g.column<3>()[j]==family/250 &&
                        g.column<4>()[j]==visits && g.column<5>()[j]==last &&
                        (visits || g.column<2>()[j]==key),"inconsistent account clock");
                require(paid<=balance && g.column<0>()[j]==balance-paid &&
                        paid>=std::min(balance,4*visits) && paid<=32*visits,
                        "invalid household transfer");
                for (U32 i=4*j;i<4*j+4;++i) {
                    const auto id=r.handle(i);
                    const auto x=draw(seed,id.value(),1,0);
                    // y=(3*x+noise+attribute)/4 stays below or equal to
                    // 1023+255 by induction from its initial range 500..999.
                    const auto level=r.column<7>()[i];
                    require(id.generation==1 && r.column<0>()[i]==id.value() &&
                            r.column<1>()[i]==family && r.column<2>()[i]==(x>>16)%50'000 &&
                            r.column<3>()[i]==family/250 && r.column<4>()[i]==(x>>32) &&
                            r.column<5>()[i]==(x&63) && r.column<6>()[i]==((x>>6)&255) &&
                            level<=1278 && (visits || level==500+x%500) && !r.column<8>()[i],
                            "inconsistent resident record");
                }
            }
        }
    }

    U64 audit(U64 days) const {
        U64 sum=0;
        for (U32 p=0;p<groups.page_count();++p) {
            auto g=groups.page(p);
            auto r=rows.page(p);
            for (U32 j=0;j<g.size();++j) {
                const auto global=g.first()+j;
                require(g.column<4>()[j]==days,"missing or repeated update");
                require(g.column<0>()[j]+g.column<1>()[j]==
                    1'000'000+(draw(seed,global,0,0)&4095),"account mismatch");
                sum+=mix64(g.column<2>()[j]+g.column<1>()[j]);
                for (U32 i=4*j;i<4*j+4;++i) {
                    require(r.column<0>()[i]==r.handle(i).value(),"identity mismatch");
                    require(r.column<1>()[i]==global,"membership mismatch");
                    sum+=mix64(r.column<0>()[i]+r.column<7>()[i]);
                }
            }
        }
        return sum;
    }
};
} // namespace lab
