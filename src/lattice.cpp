#include <meridian/lattice.hpp>
#include <stdexcept>

namespace meridian::planet {
Lattice::Lattice(std::uint32_t w,std::uint32_t h,std::uint8_t level)
    : width_(w),height_(h),count_(w*h*(level==255?1u:6u)),level_(level) {}
Lattice Lattice::rectangle(std::uint32_t w,std::uint32_t h) {
    if (!w || !h || std::uint64_t{w}*h>=no_cell)
        throw std::invalid_argument("invalid raster dimensions");
    return {w,h,255};
}
Lattice Lattice::globe(std::uint8_t level) {
    if (level>14) throw std::invalid_argument("dense sphere exceeds 32-bit addressing");
    return {1u<<level,1u<<level,level};
}
CellIndex Lattice::index(Cell c) const {
    if (!spherical() || c.level!=level_ || !c.valid())
        throw std::invalid_argument("wrong spherical grid");
    return (static_cast<CellIndex>(c.face)*height_+c.y)*width_+c.x;
}
Cell Lattice::cell(CellIndex i) const {
    if (!spherical() || i>=count_) throw std::out_of_range("invalid globe sample");
    return {static_cast<Face>(i>>(2*level_)),level_,i&(width_-1),(i>>level_)&(width_-1)};
}
CellIndex Lattice::index(std::uint32_t x,std::uint32_t y) const {
    if (spherical() || x>=width_ || y>=height_) throw std::out_of_range("invalid local sample");
    return y*width_+x;
}
std::array<CellIndex,4> Lattice::neighbors(CellIndex i) const {
    if (i>=count_) throw std::out_of_range("invalid grid sample");
    if (!spherical()) {
        const auto x=i%width_;
        return {x?i-1:no_cell,x+1==width_?no_cell:i+1,
            i<width_?no_cell:i-width_,i>=count_-width_?no_cell:i+width_};
    }
    const auto mask=width_-1;
    const auto x=i&mask,y=(i>>level_)&mask;
    auto seam=[&](Side s){return index(cell(i).adjacent(s));};
    return {x?i-1:seam(Side::west),x<mask?i+1:seam(Side::east),
            y?i-width_:seam(Side::south),y<mask?i+width_:seam(Side::north)};
}
} // namespace meridian::planet
