#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace meridian::planet {

struct Point {
    double x{}, y{};
    constexpr Point operator+(Point v) const noexcept { return {x+v.x,y+v.y}; }
    constexpr Point operator-(Point v) const noexcept { return {x-v.x,y-v.y}; }
    constexpr Point operator*(double s) const noexcept { return {x*s,y*s}; }
};
struct Vec {
    double x{}, y{}, z{};
    constexpr Vec operator+(Vec v) const noexcept { return {x+v.x,y+v.y,z+v.z}; }
    constexpr Vec operator-(Vec v) const noexcept { return {x-v.x,y-v.y,z-v.z}; }
    constexpr Vec operator-() const noexcept { return {-x,-y,-z}; }
    constexpr Vec operator*(double s) const noexcept { return {x*s,y*s,z*s}; }
    constexpr bool operator==(const Vec&) const = default;
};

constexpr double dot(Vec a, Vec b) noexcept { return a.x*b.x+a.y*b.y+a.z*b.z; }
constexpr Vec cross(Vec a, Vec b) noexcept {
    return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};
}
double length(Vec a) noexcept;
Vec unit(Vec a);
Vec rotate(Vec v, Vec axis, double radians);
double angle(Vec a, Vec b);

// A local east/north tangent frame, valid at the poles too. Positions on
// the sphere are unit directions. Heights and offsets are in metres.
class Frame {
public:
    explicit Frame(Vec focus = {0,0,1}, Vec north_hint = {0,1,0});
    Vec center() const noexcept { return n_; }
    Vec right() const noexcept { return x_; }
    Vec up() const noexcept { return y_; }
    Vec surface(Point offset_m, double radius) const;
    std::optional<Point> local(Vec surface, double radius) const;
    Frame rotated(Vec axis, double radians) const;
private:
    Vec x_, y_, n_;
};

enum class Face : std::uint8_t { px, nx, py, ny, pz, nz };
enum class Side : std::uint8_t { west, east, south, north };
struct Axes { Vec x,y,normal; };
Axes axes(Face face);

// 3 face bits, 5 level bits and two 28-bit indices. Local y increases
// toward the face's north edge. Canonical seam owner prefers X, then Y.
struct Cell {
    Face face{};
    std::uint8_t level{};
    std::uint32_t x{}, y{};
    constexpr bool operator==(const Cell&) const = default;
    bool valid() const noexcept;
    std::uint64_t key() const;
    static Cell from_key(std::uint64_t key);
    static Cell locate(Vec direction, std::uint8_t level);
    Cell adjacent(Side side) const;
    Cell parent() const;
    std::array<Cell,4> children() const;
    Vec sample(double u = .5, double v = .5) const;
    // True solid angle. Multiply by radius squared for surface area.
    double solid_angle() const;
};

struct Viewport { std::uint32_t width, height; };
struct Lens {
    double base_span = 80;              // Short side at zoom 0, in metres.
    double min_zoom = -1.7;
    double max_zoom = 17.7;
    double flatten_end = 2.85;          // Full 2:1 up to this level.
    double upright_start = 8.35;        // Circular planet by this level.
};
struct Projected {
    Point pixel;
    double facing;                      // Negative on the far hemisphere.
    bool visible;
};
struct LocalFloat { float x,y,z; };

class Camera {
public:
    Camera(double radius_m, Viewport viewport, Lens lens = {}, Frame frame = Frame{});
    double radius() const noexcept { return radius_; }
    double zoom() const noexcept { return z_; }
    double span() const noexcept { return span_; }
    double compression() const noexcept { return compression_; }
    double pixels_per_metre() const noexcept { return scale_; }
    Viewport viewport() const noexcept { return size_; }
    Point center() const noexcept { return {size_.width*.5,size_.height*.5}; }
    const Frame& frame() const noexcept { return frame_; }
    const Lens& lens() const noexcept { return lens_; }
    // Keep the visible short-side span in metres (useful in orbit).
    void resize(Viewport viewport);
    // Preserve the center and horizontal pixels per metre instead. The
    // lens still controls vertical compression. False means the requested
    // scale was clamped, but the new viewport was installed.
    [[nodiscard]] bool resize_keep_scale(Viewport viewport);
    void focus(Frame frame) noexcept { frame_ = frame; }
    void orbit(Vec axis, double radians);
    void set_zoom(double z);
    // Keeps the ground point beneath the cursor fixed, including when
    // compression changes. If the cursor is in space, zoom about the center.
    // False means no exact pointer lock was geometrically possible.
    bool zoom_at(double z, Point pixel);
    bool drag(Point from, Point to);
    std::optional<Vec> pick(Point pixel) const;
    Projected project(Vec direction, double height_m = 0) const;
    LocalFloat relative(Vec direction, double height_m = 0) const;

private:
    void align(Vec from, Vec to);
    double radius_, z_{}, span_{}, compression_{}, scale_{};
    Viewport size_;
    Lens lens_;
    Frame frame_;
};

// Great-circle focus and parallel-transported heading. The minimum apex
// needed for a long journey is chosen from the physical separation. Sample
// with any normalized time, including in reverse, without accumulation.
class Flight {
public:
    Flight(const Camera& start, Frame destination, double destination_zoom);
    void sample(Camera& camera, double progress) const;
    double apex() const noexcept { return apex_; }
private:
    Frame a_, b_;
    Vec axis_{};
    double start_{}, finish_{}, apex_{}, arc_{}, twist_{};
};

// The caller chooses tile size and native pixel density. Floor and rounding
// are deliberately deferred until picking a cell or sampling an atlas.
struct GridPoint {
    std::int32_t x,y;
    bool operator==(const GridPoint&) const = default;
};
struct IsoGrid {
    double metres = 4;
    Point offset(Point grid) const;
    Point coordinates(Point offset_m) const;
    double zoom_for(const Camera& camera, double displayed_tile_width = 64) const;
    // Cells are centered on integer coordinates. For rectangular footprints
    // a picked address is the minimum corner, with the center nearest to the
    // pointer. Ties go to the larger coordinate on each axis.
    Vec anchor(const Frame& origin,double radius,GridPoint address,
               std::uint32_t width=1,std::uint32_t height=1) const;
    std::optional<GridPoint> pick(const Camera& camera,const Frame& origin,Point pixel,
               std::uint32_t width=1,std::uint32_t height=1) const;
};

} // namespace meridian::planet
