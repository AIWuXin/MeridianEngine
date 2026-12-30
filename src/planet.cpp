#include <meridian/planet.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace meridian::planet {
namespace {
constexpr double pi = std::numbers::pi;
void require(bool ok) {
    if (!ok) throw std::invalid_argument("invalid planet geometry");
}
void positive(double x) { require(x > 0 && std::isfinite(x)); }
void finite(Point p) { require(std::isfinite(p.x) && std::isfinite(p.y)); }
void level_ok(std::uint8_t level) { require(level <= 28); }
double smooth(double x) {
    x = std::clamp(x,0.,1.);
    return x*x*(3-2*x);
}
double triangle(Vec a, Vec b, Vec c) {
    return 2*std::atan2(std::abs(dot(a,cross(b-a,c-a))),1+dot(a,b)+dot(b,c)+dot(c,a));
}
}
double length(Vec a) noexcept { return std::sqrt(dot(a,a)); }
Vec unit(Vec a) {
    auto d = length(a);
    positive(d);
    return a*(1/d);
}
Vec rotate(Vec v, Vec axis, double radians) {
    axis = unit(axis);
    require(std::isfinite(radians));
    const auto c = std::cos(radians);
    return v*c + cross(axis,v)*std::sin(radians) + axis*((1-c)*dot(axis,v));
}
double angle(Vec a, Vec b) {
    a = unit(a); b = unit(b);
    return std::atan2(length(cross(a,b)),dot(a,b));
}
Frame::Frame(Vec n, Vec north) : n_(unit(n)) {
    north = unit(north);
    if (std::abs(dot(n_,north)) > 1-1e-12)
        north = std::abs(n_.z) < .9 ? Vec{0,0,1} : Vec{0,1,0};
    x_ = unit(cross(north,n_));
    y_ = unit(cross(n_,x_));
}
Vec Frame::surface(Point offset, double radius) const {
    positive(radius); finite(offset);
    const double r = std::hypot(offset.x,offset.y);
    if (r == 0) return n_;
    const double theta = r / radius;
    require(theta < pi);
    return unit(n_*std::cos(theta)+(x_*offset.x+y_*offset.y)*(std::sin(theta)/r));
}
std::optional<Point> Frame::local(Vec v, double radius) const {
    positive(radius);
    v = unit(v);
    const Point p{dot(v-n_,x_),dot(v-n_,y_)};
    const double sin_theta = std::hypot(p.x,p.y);
    const auto cos_theta = dot(v,n_);
    if (sin_theta < 1e-14) {
        if (cos_theta < 0) return std::nullopt;
        return Point{};
    }
    return p*(radius*std::atan2(sin_theta,cos_theta)/sin_theta);
}
Frame Frame::rotated(Vec axis, double theta) const {
    return Frame{rotate(n_,axis,theta),rotate(y_,axis,theta)};
}

Axes axes(Face face) {
    constexpr Vec X{1,0,0},Y{0,1,0},Z{0,0,1};
    switch (face) {
        case Face::px: return {-Z,Y,X};
        case Face::nx: return {Z,Y,-X};
        case Face::py: return {X,-Z,Y};
        case Face::ny: return {X,Z,-Y};
        case Face::pz: return {X,Y,Z};
        case Face::nz: return {-X,Y,-Z};
    }
    throw std::invalid_argument("invalid face");
}
namespace {
Face major(Vec v) {
    const double x = std::abs(v.x), y = std::abs(v.y), z = std::abs(v.z);
    if (x >= y && x >= z) return v.x >= 0 ? Face::px : Face::nx;
    if (y >= z) return v.y >= 0 ? Face::py : Face::ny;
    return v.z >= 0 ? Face::pz : Face::nz;
}
Cell on_face(Vec v, Face f, std::uint8_t l) {
    const auto a = axes(f);
    const auto d = dot(v,a.normal);
    const auto n = 1u << l;
    auto index = [=](double s) {
        return static_cast<std::uint32_t>(std::clamp((s/d+1.)*(n*.5),0.,double(n-1)));
    };
    return {f,l,index(dot(v,a.x)),index(dot(v,a.y))};
}
}
bool Cell::valid() const noexcept {
    return face <= Face::nz && level <= 28 && x < (1u << level) && y < (1u << level);
}
std::uint64_t Cell::key() const {
    require(valid());
    return (static_cast<std::uint64_t>(face)<<61) | (std::uint64_t{level}<<56) |
        (std::uint64_t{x}<<28) | y;
}
Cell Cell::from_key(std::uint64_t id) {
    auto result = Cell{static_cast<Face>(id>>61),static_cast<std::uint8_t>((id>>56)&31),
        static_cast<std::uint32_t>((id>>28)&0xfffffff),static_cast<std::uint32_t>(id&0xfffffff)};
    require(result.valid());
    return result;
}
Cell Cell::locate(Vec v, std::uint8_t l) {
    level_ok(l);
    positive(length(v));
    return on_face(v,major(v),l);
}
Vec Cell::sample(double u, double v) const {
    require(valid() && u >= 0 && u <= 1 && v >= 0 && v <= 1);
    const auto a = axes(face);
    const auto scale = 2. / (1u << level);
    return unit(a.normal + a.x*((x+u)*scale-1.) + a.y*((y+v)*scale-1.));
}
Cell Cell::adjacent(Side side) const {
    require(valid() && side <= Side::north);
    const auto n = 1u << level;
    if (side == Side::west && x) return {face,level,x-1,y};
    if (side == Side::east && x+1 < n) return {face,level,x+1,y};
    if (side == Side::south && y) return {face,level,x,y-1};
    if (side == Side::north && y+1 < n) return {face,level,x,y+1};
    // Cross the exact shared edge midpoint, with the neighbor's normal
    // chosen explicitly. No epsilon probe at seams or cube corners.
    const auto a = axes(face);
    bool horizontal = side == Side::east || side == Side::west;
    auto normal = horizontal ? a.x : a.y;
    if (side == Side::west || side == Side::south) normal = -normal;
    const double along = (2.*(horizontal ? y : x)+1)/n-1;
    const auto midpoint = a.normal + normal + (horizontal ? a.y : a.x)*along;
    return on_face(midpoint,major(normal),level);
}
Cell Cell::parent() const {
    require(valid() && level);
    return {face,static_cast<std::uint8_t>(level-1),x/2,y/2};
}
std::array<Cell,4> Cell::children() const {
    require(valid() && level < 28);
    const auto l = static_cast<std::uint8_t>(level+1);
    return {Cell{face,l,x*2,y*2},Cell{face,l,x*2+1,y*2},
            Cell{face,l,x*2,y*2+1},Cell{face,l,x*2+1,y*2+1}};
}
double Cell::solid_angle() const {
    const auto a = sample(0,0), b = sample(1,0), c = sample(1,1), d = sample(0,1);
    return triangle(a,b,c)+triangle(a,c,d);
}

Camera::Camera(double radius, Viewport size, Lens lens, Frame frame)
    : radius_(radius), size_(size), lens_(lens), frame_(frame) {
    positive(radius);
    require(size.width && size.height);
    positive(lens.base_span);
    require(lens.min_zoom < lens.max_zoom && lens.flatten_end < lens.upright_start);
    positive(lens.base_span * std::exp2(lens.min_zoom));
    positive(lens.base_span * std::exp2(lens.max_zoom));
    set_zoom(0);
}
void Camera::resize(Viewport size) {
    require(size.width && size.height);
    size_ = size;
    set_zoom(z_);
}
bool Camera::resize_keep_scale(Viewport size) {
    require(size.width && size.height);
    // A ratio of viewport dimensions remains finite even at extreme zoom.
    const auto ratio=static_cast<double>(std::min(size.width,size.height))/
        std::min(size_.width,size_.height);
    const auto desired=z_+std::log2(ratio);
    size_=size;
    set_zoom(desired);
    return z_==desired;
}
void Camera::orbit(Vec axis, double radians) { frame_ = frame_.rotated(axis,radians); }
void Camera::set_zoom(double z) {
    require(std::isfinite(z));
    z_ = std::clamp(z,lens_.min_zoom,lens_.max_zoom);
    span_ = lens_.base_span*std::exp2(z_);
    scale_ = std::min(size_.width,size_.height)/span_;
    compression_ = .5+.5*smooth((z_-lens_.flatten_end)/(lens_.upright_start-lens_.flatten_end));
}
std::optional<Vec> Camera::pick(Point p) const {
    finite(p);
    const auto delta = p-center();
    const double x = delta.x/(scale_*radius_), y = -delta.y/(scale_*radius_*compression_);
    const double d2 = x*x+y*y;
    if (d2 > 1+1e-14) return std::nullopt;
    const double z = std::sqrt(std::max(0.,1-d2));
    return unit(frame_.center()*z+frame_.right()*x+frame_.up()*y);
}
Projected Camera::project(Vec v, double height) const {
    v = unit(v);
    positive(radius_+height);
    const auto delta = v-frame_.center();
    const double facing = dot(frame_.center(),v);
    const auto x = dot(frame_.right(),delta)*(radius_+height);
    const auto y = dot(frame_.up(),delta)*(radius_+height)*compression_
        + height*std::sqrt(1.-compression_*compression_);
    const Point p = center()+Point{x,-y}*scale_;
    const bool inside = p.x >= 0 && p.x < size_.width && p.y >= 0 && p.y < size_.height;
    return {p,facing,facing >= 0 && inside};
}
LocalFloat Camera::relative(Vec v, double h) const {
    positive(radius_+h);
    const auto d = unit(v)*(radius_+h)-frame_.center()*radius_;
    return {static_cast<float>(dot(d,frame_.right())),static_cast<float>(dot(d,frame_.up())),
            static_cast<float>(dot(d,frame_.center()))};
}
void Camera::align(Vec from, Vec to) {
    const auto a = cross(from,to);
    const auto s = length(a), c = dot(from,to);
    if (s > 1e-16) frame_ = frame_.rotated(a,std::atan2(s,c));
    else if (c < 0) {
        const auto axis = std::abs(dot(from,frame_.right())) < .9 ? frame_.right() : frame_.up();
        frame_ = frame_.rotated(cross(from,axis),pi);
    }
}
bool Camera::zoom_at(double z, Point p) {
    const auto anchor = pick(p);
    set_zoom(z);
    const auto target = pick(p);
    if (!anchor || !target) return false;
    align(*target,*anchor);
    return true;
}
bool Camera::drag(Point from, Point to) {
    auto a = pick(from), b = pick(to);
    if (!a || !b) return false;
    align(*b,*a);
    return true;
}
Flight::Flight(const Camera& camera, Frame destination, double zoom)
    : a_(camera.frame()), b_(destination), start_(camera.zoom()) {
    require(std::isfinite(zoom));
    const auto& lens = camera.lens();
    finish_ = std::clamp(zoom,lens.min_zoom,lens.max_zoom);
    auto axis = cross(a_.center(),b_.center());
    arc_ = angle(a_.center(),b_.center());
    axis_ = length(axis) > 1e-13 ? unit(axis) : a_.up();
    const auto arrived = a_.rotated(axis_,arc_);
    twist_ = std::atan2(dot(cross(arrived.up(),b_.up()),b_.center()),
                        dot(arrived.up(),b_.up()));
    const auto distance = 1.5*arc_*camera.radius();
    const auto peak = std::log2(std::max(distance/lens.base_span,std::exp2(lens.min_zoom)));
    apex_ = std::clamp(std::max({peak,start_,finish_}),lens.min_zoom,lens.max_zoom);
}
void Flight::sample(Camera& c, double progress) const {
    require(std::isfinite(progress));
    if (progress <= 0) { c.focus(a_); c.set_zoom(start_); return; }
    if (progress >= 1) { c.focus(b_); c.set_zoom(finish_); return; }
    const auto climb = apex_-start_;
    const auto descent = apex_-finish_;
    const auto traverse = std::min(6.,arc_*c.radius()/(c.lens().base_span*std::exp2(apex_))*7.);
    const double length = climb+descent+traverse;
    double u = smooth(progress);
    if (length > 1e-9) {
        const double d = progress*length;
        double z = apex_;
        if (d < climb) z = start_+climb*smooth(d/climb);
        else if (d > climb+traverse && descent > 0)
            z = apex_-descent*smooth((d-climb-traverse)/descent);
        c.set_zoom(z);
        const double lo = std::max(0.,climb-std::min(2.,climb*.6));
        const double hi = std::min(length,climb+traverse+std::min(2.,descent*.6));
        if (hi-lo>1e-9) u = smooth((d-lo)/(hi-lo));
    } else c.set_zoom(start_+(finish_-start_)*u);
    auto frame = a_.rotated(axis_,arc_*u);
    c.focus(frame.rotated(frame.center(),twist_*u));
}

Point IsoGrid::offset(Point g) const {
    positive(metres); finite(g);
    return Point{g.x-g.y,-g.x-g.y}*(metres/std::numbers::sqrt2);
}
Point IsoGrid::coordinates(Point p) const {
    positive(metres); finite(p);
    return Point{p.x-p.y,-p.x-p.y}*(1./(metres*std::numbers::sqrt2));
}
double IsoGrid::zoom_for(const Camera& c, double width) const {
    positive(metres); positive(width);
    const auto size = c.viewport();
    return std::log2(std::min(size.width,size.height)*metres*std::numbers::sqrt2
                    /(width*c.lens().base_span));
}
Vec IsoGrid::anchor(const Frame& origin,double radius,GridPoint a,
                    std::uint32_t width,std::uint32_t height) const {
    require(width && height && std::int64_t{a.x}+width-1<=INT32_MAX &&
            std::int64_t{a.y}+height-1<=INT32_MAX);
    return origin.surface(offset({a.x+(width-1)*.5,a.y+(height-1)*.5}),radius);
}
std::optional<GridPoint> IsoGrid::pick(const Camera& camera,const Frame& origin,Point pixel,
                std::uint32_t width,std::uint32_t height) const {
    require(width && height);
    positive(metres);
    const auto dir=camera.pick(pixel);
    if (!dir) return {};
    const auto local=origin.local(*dir,camera.radius());
    if (!local) return {};
    const auto cell=coordinates(*local);
    // Avoid flickering between two addresses at a projected half-cell tie.
    // Never cast to a signed coordinate until the whole rectangle fits.
    constexpr double epsilon=1e-8;
    const auto x=std::floor(cell.x-(width-1)*.5+.5+epsilon);
    const auto y=std::floor(cell.y-(height-1)*.5+.5+epsilon);
    if (!(x>=INT32_MIN && y>=INT32_MIN && x+width-1<=INT32_MAX && y+height-1<=INT32_MAX))
        return {};
    return GridPoint{static_cast<std::int32_t>(x),static_cast<std::int32_t>(y)};
}
} // namespace meridian::planet
