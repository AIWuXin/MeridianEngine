#include <meridian/event_order.hpp>
#include <meridian/executor.hpp>
#include <algorithm>
#include <bit>
#include <cstddef>
#include <tuple>

namespace meridian {
namespace {
using U32=std::uint32_t;
auto key(const Event& e) noexcept { return std::tie(e.tick,e.phase,e.source,e.sequence); }
bool less(const Event& a,const Event& b) noexcept { return key(a)<key(b); }
bool strict(std::span<const Event> v) noexcept {
    for (std::size_t i=1;i<v.size();++i) if (!less(v[i-1],v[i])) return false;
    return true;
}
constexpr auto offsets() {
    std::array<std::size_t,20> seq{};
    std::size_t k=0;
    auto add=[&](std::size_t base,std::size_t width) {
        for (std::size_t i=0;i<width;++i)
            seq[k++]=base+(std::endian::native==std::endian::little?i:width-1-i);
    };
    add(offsetof(Event,sequence),4);
    add(offsetof(Event,source),4);
    add(offsetof(Event,phase),4);
    add(offsetof(Event,tick),8);
    return seq;
}
unsigned digit(const Event& e,std::size_t offset) noexcept {
    return reinterpret_cast<const unsigned char*>(&e)[offset];
}
Event changed(std::span<const Event> data,Event first) noexcept {
    Event mask{};
    for (auto& e:data) {
        mask.tick|=e.tick^first.tick;
        mask.phase|=e.phase^first.phase;
        mask.source|=e.source^first.source;
        mask.sequence|=e.sequence^first.sequence;
    }
    return mask;
}

// A lexicographically monotone projection of the leading 18 variable key
// bits. Discard only constant positions at the ends of fields. Lower-order
// differences are resolved by a full key comparison within the final bins.
struct Prefix {
    struct Part {
        std::uint64_t mask=0;
        unsigned right=0,left=0;
        U32 operator()(std::uint64_t v) const noexcept {
            return static_cast<U32>((v&mask)>>right)<<left;
        }
    };
    Part tick,phase,source,sequence;
    explicit Prefix(Event m) {
        unsigned left=18;
        auto add=[&](std::uint64_t bits) {
            if (!bits || !left) return Part{};
            const auto hi=static_cast<unsigned>(std::bit_width(bits));
            const auto n=std::min(left,hi-static_cast<unsigned>(std::countr_zero(bits)));
            left-=n;
            return Part{bits,hi-n,left};
        };
        tick=add(m.tick);
        phase=add(m.phase);
        source=add(m.source);
        sequence=add(m.sequence);
    }
    U32 operator()(const Event& e) const noexcept {
        return tick(e.tick)|phase(e.phase)|source(e.source)|sequence(e.sequence);
    }
};

// A few distant timestamps can consume every leading bit while almost all
// work belongs to one local time window. Identify a *candidate* interval
// from samples. Check every key against its exact prefix when scattering.
// No estimate decides ordering, duplicate detection or eligibility.
struct Window {
    Event keep{},fixed{};
    Event suffix;
    Window(Event mask,const Event& lo,const Event& hi):suffix(mask) {
        bool more=true;
        auto take=[&](auto Event::* field) {
            if (!more) return;
            using T=decltype((Event{}.*field)+0u);
            const T diff=(lo.*field)^(hi.*field);
            if (diff) more=false;
            // Use the entire low bit range below the highest difference.
            // Never discard a bit just because it was absent in the sample.
            const T low=diff?(std::bit_floor(diff)-1)|std::bit_floor(diff):0;
            keep.*field=(mask.*field)&~low;
            fixed.*field=(lo.*field)&(keep.*field);
            suffix.*field&=low;
        };
        take(&Event::tick); take(&Event::phase);
        take(&Event::source); take(&Event::sequence);
    }
    U32 bucket(const Event& e,const Prefix& center) const noexcept {
        auto t=e.tick&keep.tick;
        if (t!=fixed.tick) return t<fixed.tick?0:255;
        auto p=e.phase&keep.phase;
        if (p!=fixed.phase) return p<fixed.phase?0:255;
        auto s=e.source&keep.source;
        if (s!=fixed.source) return s<fixed.source?0:255;
        auto q=e.sequence&keep.sequence;
        if (q!=fixed.sequence) return q<fixed.sequence?0:255;
        return 1+((center(e)*254u)>>18);
    }
};

void finish_bin(Event* a,Event* b) {
    if (b-a>28) { std::sort(a,b,less); return; }
    for (auto it=a+1;it<b;++it) {
        if (!less(*it,it[-1])) continue;
        auto v=*it;
        auto slot=it;
        do {
            *slot=slot[-1];
            --slot;
        } while (slot!=a && less(v,slot[-1]));
        *slot=v;
    }
}
}

bool EventSorter::order(std::span<Event> events,Executor* workers) {
    stats_={};
    auto capacity=[&] {
        return scratch_.capacity()*sizeof(Event)+histogram_.capacity()*sizeof(Histogram)+
               dense_.capacity()*sizeof(U32)+probes_.capacity()*sizeof(Probe);
    };
    stats_.scratch_bytes=capacity();
    if (events.size()<2) return true;
    std::size_t left=0,right=events.size();
    while (left+1<right && less(events[left],events[left+1])) ++left;
    if (left+1==right) return true;
    while (right>left+2 && less(events[right-2],events[right-1])) --right;
    if (right-left<events.size()/2) {
        // The exterior runs are already strictly ordered. Expand to include
        // any prefix/suffix elements that overlap the disordered key range.
        const auto bad=events.subspan(left,right-left);
        auto [lo,hi]=std::minmax_element(bad.begin(),bad.end(),less);
        auto prefix=events.first(left),suffix=events.subspan(right);
        left=static_cast<std::size_t>(std::lower_bound(prefix.begin(),prefix.end(),*lo,less)-prefix.begin());
        right+=static_cast<std::size_t>(std::upper_bound(suffix.begin(),suffix.end(),*hi,less)-suffix.begin());
    } else { left=0; right=events.size(); }
    auto data=events.subspan(left,right-left);
    stats_.reordered=data.size();
    if (data.size()<2048 || data.size()>UINT32_MAX) {
        std::sort(data.begin(),data.end(),less);
        return strict(data);
    }
    constexpr auto sequence=offsets();
    const auto n=static_cast<U32>(data.size());
    const bool parallel=workers && workers->lanes()>1 && n>=65536;
    constexpr U32 grain=32768;
    const auto blocks=parallel?1+(n-1)/grain:1;
    Event mask{};
    if (parallel) {
        probes_.resize(blocks);
        workers->run(n,grain,[&](U32 block,Range r) {
            probes_[block].variation=changed(data.subspan(r.begin,r.size()),data.front());
        });
        for (const auto& probe:probes_) {
            mask.tick|=probe.variation.tick;
            mask.phase|=probe.variation.phase;
            mask.source|=probe.variation.source;
            mask.sequence|=probe.variation.sequence;
        }
    } else mask=changed(data,data.front());
    // If only one field varies and the range is dense, the sorted keys
    // are known. Scatter just the payloads and detect duplicates by bit.
    if ((mask.tick!=0)+(mask.phase!=0)+(mask.source!=0)+(mask.sequence!=0)==1) {
        const auto attempt=[&]<auto field>() -> int {
            auto low=data[0].*field, high=low;
            if (parallel) {
                workers->run(n,grain,[&](U32 block,Range r) {
                    auto a=data[r.begin].*field,b=a;
                    for (auto& e:data.subspan(r.begin+1,r.size()-1)) {
                        a=std::min(a,e.*field);
                        b=std::max(b,e.*field);
                    }
                    probes_[block].low=a;
                    probes_[block].high=b;
                });
                for (const auto& probe:probes_) {
                    low=std::min(low,static_cast<decltype(low)>(probe.low));
                    high=std::max(high,static_cast<decltype(high)>(probe.high));
                }
            } else for (const auto& e:data) {
                low=std::min(low,e.*field);
                high=std::max(high,e.*field);
            }
            if (high-low!=n-1) return -1;
            stats_.direct=true;
            if (parallel) {
                // Partition key/payload pairs, not entire events. Give each
                // worker a disjoint key interval even for duplicate input.
                const auto shift=static_cast<unsigned>(std::bit_width(n-1))-8;
                auto index=[&](const Event& e) { return static_cast<U32>((e.*field)-low); };
                histogram_.resize(blocks);
                dense_.resize(std::size_t{2}*n+(std::size_t{n}+31)/32);
                stats_.blocks=blocks;
                stats_.scratch_bytes=capacity();
                workers->run(n,grain,[&](U32 block,Range r) {
                    auto& bins=histogram_[block];
                    bins.fill(0);
                    for (const auto& e:data.subspan(r.begin,r.size())) ++bins[index(e)>>shift];
                });
                U32 used=0;
                for (U32 i=0;i<256;++i) {
                    for (auto& bins:histogram_) {
                        const auto size=bins[i];
                        bins[i]=used;
                        used+=size;
                    }
                    if (used!=std::min<std::uint64_t>(n,std::uint64_t{i+1}<<shift)) return 0;
                }
                workers->run(n,grain,[&](U32 block,Range r) {
                    auto& pos=histogram_[block];
                    for (const auto& e:data.subspan(r.begin,r.size())) {
                        const auto id=index(e);
                        const auto at=std::size_t{2}*pos[id>>shift]++;
                        dense_[at]=id;
                        dense_[at+1]=e.payload;
                    }
                });
                auto* bits=dense_.data()+std::size_t{2}*n;
                std::fill(bits,dense_.data()+dense_.size(),0);
                std::array<std::uint8_t,256> invalid{};
                workers->run(n,1u<<shift,[&](U32 block,Range r) {
                    for (auto i=r.begin;i<r.end;++i) {
                        const auto id=dense_[std::size_t{2}*i];
                        auto& word=bits[id/32];
                        const auto flag=1u<<(id%32);
                        if (word&flag) { invalid[block]=1; return; }
                        word|=flag;
                        data[id].*field=id+low;
                        data[id].payload=dense_[std::size_t{2}*i+1];
                    }
                });
                if (std::find(invalid.begin(),invalid.end(),1)==invalid.end()) return 1;
                // A duplicate in one interval may be found after other
                // workers wrote output. Reconstruct the original multiset
                // from the immutable key/payload pairs for cancel + retry.
                for (U32 i=0;i<n;++i) {
                    data[i].*field=dense_[std::size_t{2}*i]+low;
                    data[i].payload=dense_[std::size_t{2}*i+1];
                }
                return 0;
            }
            dense_.resize(n+((std::size_t{n}+31)/32));
            stats_.scratch_bytes=capacity();
            auto* bits=dense_.data()+n;
            std::fill(bits,dense_.data()+dense_.size(),0);
            for (const auto& e:data) {
                const auto id=static_cast<U32>((e.*field)-low);
                const U32 flag=1u<<(id%32);
                auto& word=bits[id/32];
                if (word&flag) return 0;
                word|=flag;
                dense_[id]=e.payload;
            }
            auto emit=[&](U32,Range part) {
                for (U32 i=part.begin;i<part.end;++i) {
                    data[i].*field=i+low;
                    data[i].payload=dense_[i];
                }
            };
            emit(0,{0,n});
            return 1;
        };
        const auto result=mask.tick?attempt.template operator()<&Event::tick>():
            mask.phase?attempt.template operator()<&Event::phase>():
            mask.source?attempt.template operator()<&Event::source>():
                        attempt.template operator()<&Event::sequence>();
        if (result!=-1) return result!=0;
    }
    stats_.blocks=blocks;
    scratch_.resize(n);
    histogram_.resize(blocks);
    stats_.scratch_bytes=capacity();
    auto execute=[&](auto&& fn) {
        if (parallel) workers->run(n,grain,fn);
        else fn(0,{0,n});
    };
    Event* src=data.data();
    Event* dst=scratch_.data();
    U32 varying=0;
    std::size_t top=0;
    for (auto i:sequence) if (digit(mask,i)) { ++varying; top=i; }
    if (varying>=4 && n>=65536) {
        // Partition just once across workers. Each bucket now fits in a
        // private cache on typical million-event loads. The second pass
        // writes back to the original range, avoiding a full-array copy.
        auto split=[&](auto high_byte,auto project,bool windowed=false) {
            execute([&](U32 block,Range r) {
                auto& bins=histogram_[block];
                bins.fill(0);
                for (U32 i=r.begin;i<r.end;++i) ++bins[high_byte(src[i])];
            });
            std::array<U32,257> bounds{};
            U32 peak=0;
            for (U32 k=0;k<256;++k) {
                U32 end=bounds[k];
                for (auto& bins:histogram_) {
                    const U32 size=bins[k];
                    bins[k]=end;
                    end+=size;
                }
                peak=std::max(peak,end-bounds[k]);
                bounds[k+1]=end;
            }
            if (peak>n/4) return -1; // Skewed high bits: keep the general path.
            stats_.partitioned=true;
            stats_.windowed=windowed;
            stats_.passes=2;
            execute([&](U32 block,Range r) {
                auto& pos=histogram_[block];
                for (U32 i=r.begin;i<r.end;++i) dst[pos[high_byte(src[i])]++]=src[i];
            });
            std::array<std::uint8_t,256> duplicate{};
            auto finish=[&](U32,Range jobs) {
                std::array<U32,1024> bins;
                for (auto k=jobs.begin;k<jobs.end;++k) {
                    auto a=bounds[k],b=bounds[k+1];
                    if (a==b) continue;
                    if (b-a<128 || (windowed && (!k || k==255))) {
                        std::copy(dst+a,dst+b,src+a);
                        finish_bin(src+a,src+b);
                    } else {
                        bins.fill(0);
                        for (U32 i=a;i<b;++i) ++bins[project(dst[i])&1023u];
                        auto end=a;
                        for (auto& at:bins) {
                            auto size=at;
                            at=end;
                            end+=size;
                        }
                        for (U32 i=a;i<b;++i) src[bins[project(dst[i])&1023u]++]=dst[i];
                        auto first=a;
                        for (auto last:bins) {
                            if (last-first>1) finish_bin(src+first,src+last);
                            first=last;
                        }
                    }
                    duplicate[k]=!strict({src+a,b-a});
                }
            };
            if (parallel) workers->run(256,1,finish);
            else finish(0,{0,256});
            return std::find(duplicate.begin(),duplicate.end(),1)==duplicate.end()?1:0;
        };
        Prefix head(mask);
        std::array<Event,65> sample;
        for (U32 i=0;i<sample.size();++i)
            sample[i]=data[(std::uint64_t{2*i+1}*n)/(2*sample.size())];
        std::sort(sample.begin(),sample.end(),less);
        const auto& lo=sample[4];
        const auto& hi=sample[60];
        if ((head(lo)>>10)==(head(hi)>>10) && less(lo,hi)) {
            Window window(mask,lo,hi);
            Prefix center(window.suffix);
            auto window_bucket=[&](const Event& e){return window.bucket(e,center);};
            auto project=[&](const Event& e){return (center(e)*254u)>>8;};
            auto result=split(window_bucket,project,true);
            if (result!=-1) return result!=0;
        }
        int result;
        const auto top_byte=[tick=head.tick](const Event& e) {return tick(e.tick)>>10;};
        if (head.tick.mask && !head.tick.left)
            result=split(top_byte,[tick=head.tick](const Event& e) {return tick(e.tick);});
        else if (head.tick.mask && head.tick.left<=10) result=split(top_byte,head);
        else result=split([head](const Event& e) {return head(e)>>10;},head);
        if (result!=-1) return result!=0;
    }
    // Full-width random keys need too many complete memory passes. Split
    // by the most significant differing byte and sort independent buckets.
    const bool bucket_sort=varying>8;
    std::array<U32,257> boundaries{};
    for (const auto offset:sequence) {
        if (bucket_sort && offset!=top) continue;
        if (!digit(mask,offset)) continue;
        ++stats_.passes;
        execute([&](U32 block,Range r) {
            auto& bins=histogram_[block];
            bins.fill(0);
            for (U32 i=r.begin;i<r.end;++i) ++bins[digit(src[i],offset)];
        });
        U32 total=0;
        for (U32 i=0;i<256;++i) {
            for (auto& bins:histogram_) {
                auto count=bins[i];
                bins[i]=total;
                total+=count;
            }
            boundaries[i+1]=total;
        }
        execute([&](U32 block,Range r) {
            auto& pos=histogram_[block];
            for (U32 i=r.begin;i<r.end;++i) dst[pos[digit(src[i],offset)]++]=src[i];
        });
        std::swap(src,dst);
    }
    if (bucket_sort) {
        stats_.partitioned=true;
        auto sort_blocks=[&](U32,Range r) {
            for (U32 i=r.begin;i<r.end;++i)
                std::sort(src+boundaries[i],src+boundaries[i+1],less);
        };
        if (parallel) workers->run(256,1,sort_blocks);
        else sort_blocks(0,{0,256});
    }
    if (src!=data.data()) execute([&](U32,Range r) {
        std::copy(src+r.begin,src+r.end,data.data()+r.begin);
    });
    return strict(data);
}

bool order_events(std::span<Event> events) {
    if (events.size()<2) return true;
    if (events.size()<2048) {
        if (strict(events)) return true;
        std::sort(events.begin(),events.end(),less);
        return strict(events);
    }
    return EventSorter{}.order(events);
}
} // namespace meridian
