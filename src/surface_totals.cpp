#include <meridian/surface_totals.hpp>
#include "morton.hpp"
#include <algorithm>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace meridian::planet {
namespace {
using U64=std::uint64_t;
using U32=std::uint32_t;
}

struct SurfaceLayout::Data {
    std::vector<Vec> anchors;
    std::vector<U64> keys;
    std::vector<U32> order;

    std::pair<std::size_t,std::size_t> range(Cell cell) const {
        if (!cell.valid()) throw std::invalid_argument("invalid measurement cell");
        const auto first=detail::first_leaf(cell);
        const auto end=first+(U64{1}<<(2*(28-cell.level)));
        const auto a=std::lower_bound(keys.begin(),keys.end(),first);
        if (a==keys.end() || *a>=end) return {0,0};
        const auto b=std::lower_bound(a,keys.end(),end);
        return {static_cast<std::size_t>(a-keys.begin()),static_cast<std::size_t>(b-keys.begin())};
    }
};

SurfaceLayout::SurfaceLayout(std::span<const Vec> anchors) {
    if (anchors.size()>UINT32_MAX) throw std::length_error("too many measurement sites");
    auto data=std::make_shared<Data>();
    const auto n=anchors.size();
    data->anchors.reserve(n);
    data->keys.reserve(n);
    data->order.resize(n);
    std::vector<U64> codes;
    codes.reserve(n);
    for (const auto v:anchors) {
        data->anchors.push_back(unit(v));
        codes.push_back(detail::code(data->anchors.back()));
    }
    auto& ids=data->order;
    std::iota(ids.begin(),ids.end(),0u);
    std::sort(ids.begin(),ids.end(),[&](U32 a,U32 b){
        return codes[a]!=codes[b]?codes[a]<codes[b]:a<b;
    });
    for (auto id:ids) data->keys.push_back(codes[id]);
    data_=std::move(data);
}
U32 SurfaceLayout::size() const noexcept { return static_cast<U32>(data_->order.size()); }
std::size_t SurfaceLayout::bytes() const noexcept {
    return data_->anchors.capacity()*sizeof(Vec)+data_->keys.capacity()*sizeof(U64)+
           data_->order.capacity()*sizeof(U32);
}
Vec SurfaceLayout::anchor(U32 ordinal) const { return data_->anchors.at(ordinal); }

struct SurfaceTotals::Data {
    SurfaceLayout layout;
    std::vector<U64> prefix;
    Data(const SurfaceLayout& sites,std::span<const U64> values)
        : layout(sites) {
        prefix.reserve(values.size()+1);
        prefix.push_back(0);
        for (auto id:sites.data_->order) {
            const auto amount=values[id];
            if (amount>UINT64_MAX-prefix.back()) throw std::overflow_error("surface total overflow");
            prefix.push_back(amount+prefix.back());
        }
    }
};

SurfaceTotals SurfaceLayout::measure(std::span<const U64> values) const {
    if (values.size()!=size()) throw std::invalid_argument("wrong surface field size");
    return SurfaceTotals(std::make_shared<SurfaceTotals::Data>(*this,values));
}
SurfaceTotals::SurfaceTotals(std::shared_ptr<const Data> data) : data_(std::move(data)) {}
U64 SurfaceTotals::total() const noexcept { return data_->prefix.back(); }
std::size_t SurfaceTotals::bytes() const noexcept { return data_->prefix.capacity()*sizeof(U64); }
SurfaceLayout SurfaceTotals::layout() const noexcept { return data_->layout; }

CellTotal SurfaceTotals::query(Cell cell) const {
    const auto& geometry=*data_->layout.data_;
    const auto [a,b]=geometry.range(cell);
    if (a==b) return {};
    const auto& sums=data_->prefix;
    const auto units=sums[b]-sums[a];
    auto median=a;
    if (units && b-a>1) {
        const U64 target=sums[a]+(units-1)/2;
        const auto pos=std::upper_bound(sums.begin()+static_cast<std::ptrdiff_t>(a),
            sums.begin()+static_cast<std::ptrdiff_t>(b),target);
        median=static_cast<std::size_t>(pos-sums.begin())-1;
    }
    return {units,static_cast<U32>(b-a),geometry.order[median]};
}
std::span<const U32> SurfaceTotals::members(Cell cell) const {
    const auto& geometry=*data_->layout.data_;
    const auto [a,b]=geometry.range(cell);
    return std::span<const U32>{geometry.order}.subspan(a,b-a);
}
} // namespace meridian::planet
