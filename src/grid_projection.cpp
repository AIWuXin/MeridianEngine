#include <meridian/grid_projection.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace meridian::planet {
namespace {
void require(bool condition) {
    if (!condition) throw std::invalid_argument("invalid local grid projection");
}
double max_abs(double a,double b) noexcept { return std::max(std::abs(a),std::abs(b)); }
} // namespace

GridProjection::GridProjection(const Camera& camera,const Frame& origin,IsoGrid grid)
    :viewport_(camera.viewport()),center_(camera.center()),step_(grid.metres/camera.radius()) {
    const auto& view=camera.frame();
    // The signed vertical scale includes the texture-to-screen flip.
    const double s=camera.pixels_per_metre()*camera.radius();
    require(step_>0 && std::isfinite(step_) && s>0 && std::isfinite(s));
    scale_={s,-s*camera.compression()};
    const auto axes=[&](Vec d) {
        return Point{dot(view.right(),d)*scale_.x,dot(view.up(),d)*scale_.y};
    };
    base_=axes(origin.center()-view.center());
    const auto x=(origin.right()-origin.up())*(step_/std::numbers::sqrt2);
    const auto y=(-origin.right()-origin.up())*(step_/std::numbers::sqrt2);
    dx_=axes(x); dy_=axes(y);
    z_=dot(view.center(),origin.center());
    zx_=dot(view.center(),x); zy_=dot(view.center(),y);
}

Projected GridProjection::project(Point p) const {
    const double ax=p.x*step_,ay=p.y*step_;
    const double t=ax*ax+ay*ay;
    require(t<std::numbers::pi*std::numbers::pi);
    double c,s;
    if (t<=1./64.) {
        // cos(sqrt(t)) - 1 and sinc(sqrt(t)). At the upper bound the
        // first omitted cosine term is below 3.1e-20. Retain the small
        // difference itself until it has been multiplied by the radius.
        c=t*(-.5+t*(1./24+t*(-1./720+t*(1./40320-t/3628800))));
        s=1.+t*(-1./6+t*(1./120+t*(-1./5040+t*(1./362880-t/39916800))));
    } else {
        const auto a=std::sqrt(t);
        c=std::cos(a)-1.;
        s=std::sin(a)/a;
    }
    const auto at=center_+base_+(base_*c+(dx_*p.x+dy_*p.y)*s);
    const auto facing=z_+(z_*c+(zx_*p.x+zy_*p.y)*s);
    const bool visible=facing>=0 && at.x>=0 && at.y>=0 && at.x<viewport_.width && at.y<viewport_.height;
    return {at,facing,visible};
}

GridWindow GridProjection::window(GridWindow d,Point pad) const {
    require(pad.x>=0 && pad.y>=0 && std::isfinite(pad.x) && std::isfinite(pad.y));
    if (d.empty()) return {};
    const auto a=step_*std::hypot(max_abs(d.first.x,d.last.x),max_abs(d.first.y,d.last.y));
    require(a<std::numbers::pi);
    // Geodesic length bounds chord length. This also culls cities behind
    // the horizon without inverting a nearly singular transform.
    constexpr double eps=4e-14;
    if (z_+a<-eps) return {};
    const auto half=center_+pad;
    if (std::abs(base_.x)>half.x+(a+eps)*scale_.x ||
        std::abs(base_.y)>half.y-(a+eps)*scale_.y) return {};
    const auto det=dx_.x*dy_.y-dx_.y*dy_.x;
    if (std::abs(z_)<1e-5 || !std::isfinite(det) || std::abs(det)<1e-100) return d;

    // Invert the tangent affine image after enlarging the viewport by
    // bounds on the exact spherical terms: 1-cos(a) <= a^2/2 and
    // a-sin(a) <= a^3/6. This remains conservative even when no screen
    // corner can be picked or a long building's origin is out of view.
    const auto square=a*a;
    const auto cubic=square*a/6+eps;
    const auto x=half.x+std::abs(base_.x)*square*.5+scale_.x*cubic;
    const auto y=half.y+std::abs(base_.y)*square*.5-scale_.y*cubic;
    const auto mid_x=(base_.y*dy_.x-base_.x*dy_.y)/det;
    const auto mid_y=(base_.x*dx_.y-base_.y*dx_.x)/det;
    const auto gap_x=(x*std::abs(dy_.y)+y*std::abs(dy_.x))/std::abs(det);
    const auto gap_y=(x*std::abs(dx_.y)+y*std::abs(dx_.x))/std::abs(det);
    using I32=std::int32_t;
    auto clip=[](double mid,double gap,I32& first,I32& last) {
        if (!std::isfinite(mid) || !std::isfinite(gap)) return true;
        const auto lo=std::floor(mid-gap),hi=std::ceil(mid+gap);
        if (lo>last || hi<first) return false;
        if (lo>first) first=static_cast<I32>(lo);
        if (hi<last) last=static_cast<I32>(hi);
        return true;
    };
    if (!clip(mid_x,gap_x,d.first.x,d.last.x) || !clip(mid_y,gap_y,d.first.y,d.last.y)) return {};
    return d;
}
} // namespace meridian::planet
