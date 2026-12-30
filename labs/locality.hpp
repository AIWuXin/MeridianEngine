#pragma once
#include <array>
#include <cstdint>
#include <iostream>
#include <vector>

namespace lab::daily {
// An offline model of just the explicitly visited array lines, in stable
// logical order. This never takes a system trace or changes PMU settings.
// Associativity and size are model parameters, not detected hardware.
// It is intentionally separate from uninstrumented performance results.
template<std::size_t KiB,std::size_t Ways>
class ArrayCache {
    using U64=std::uint64_t;
    static constexpr std::size_t sets=KiB*1024/(64*Ways);
    struct Line {U64 tag{},age{};};
    std::vector<std::array<Line,Ways>> table_{sets};
    U64 references_{},misses_{};
public:
    void access(U64 line) noexcept {
        auto& set=table_[line%sets];
        auto* victim=&set.front();
        ++references_;
        for (auto& x:set) {
            if (x.age && x.tag==line) {
                x.age=references_;
                return;
            }
            if (x.age<victim->age) victim=&x;
        }
        *victim={line,references_};
        ++misses_;
    }
    U64 misses() const noexcept {return misses_;}
    U64 references() const noexcept {return references_;}
    void print() const {
        std::cout<<"model_kib="<<KiB<<" ways="<<Ways<<" line_bytes=64 references="<<references_
                 <<" simulated_misses="<<misses_<<" miss_percent="
                 <<(references_?100.*static_cast<double>(misses_)/static_cast<double>(references_):0.)<<'\n';
    }
};
class Locality {
    ArrayCache<32,8> l1_;
    ArrayCache<2048,16> l2_;
    ArrayCache<24576,12> llc_;
public:
    void touch(const void* data,std::size_t bytes) noexcept {
        const auto begin=reinterpret_cast<std::uintptr_t>(data);
        for (auto line=begin/64;line<=(begin+bytes-1)/64;++line) {
            l1_.access(line);
            l2_.access(line);
            llc_.access(line);
        }
    }
    void print() const {
        std::cout<<"cache_model=independent_lru order=logical arrays=records,results hardware=0\n";
        l1_.print();
        l2_.print();
        llc_.print();
    }
};
} // namespace lab::daily
