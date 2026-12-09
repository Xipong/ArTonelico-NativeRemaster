#pragma once
// Window-native layout uses a 1080-high, aspect-responsive logical canvas.
// Original GS geometry is confined to the explicit source adapter below.
#include "at1_camera_projection.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>
#include <type_traits>

namespace at1::ui_coordinates {
inline constexpr double reference_height = 1080.0;
inline constexpr int normalized_extent = 65536;
struct Point { double x{}, y{}; };
struct RectD {
    double left{}, top{}, right{}, bottom{}; // half-open logical units
    bool operator==(const RectD &) const = default;
};
enum class Edge { start, center, end };
// Translate a complete group in one coordinate space. An edge inset points
// inward; a center inset is a signed offset from the center.
constexpr double dock_offset(double first, double last, double edge_first, double edge_last,
                             Edge dock, double inset = 0) noexcept {
    if (dock == Edge::start) return edge_first + inset - first;
    if (dock == Edge::end) return edge_last - inset - last;
    return ((edge_first - first) + (edge_last - last)) * 0.5 + inset;
}
// Capture client and drawable dimensions together. SDL events use client
// units; rendering uses drawable pixels. A DPI transition can change either.
struct DisplayMetrics {
    int client_width{}, client_height{}, drawable_width{}, drawable_height{};
    std::uint64_t revision{};
    bool operator==(const DisplayMetrics &) const = default;
};
struct CanvasSpace {
    double width{}, height{};
    DisplayMetrics display{};
    bool operator==(const CanvasSpace &) const = default;
};
constexpr bool valid(DisplayMetrics d) noexcept {
    return d.revision && d.client_width>0 && d.client_height>0 &&
        d.drawable_width>0 && d.drawable_height>0 &&
        d.client_width<=32768 && d.client_height<=32768 &&
        d.drawable_width<=32768 && d.drawable_height<=32768;
}
constexpr CanvasSpace make_canvas(DisplayMetrics d) noexcept {
    return valid(d) ? CanvasSpace{reference_height*d.drawable_width/d.drawable_height,reference_height,d}
                    : CanvasSpace{};
}
inline bool valid(CanvasSpace s) noexcept {
    if(!valid(s.display) || !std::isfinite(s.width) || !std::isfinite(s.height))return false;
    const auto expected=make_canvas(s.display);
    return s.height==reference_height && s.width==expected.width;
}
inline bool valid(RectD r) noexcept {
    return std::isfinite(r.left) && std::isfinite(r.top) &&
        std::isfinite(r.right) && std::isfinite(r.bottom) &&
        r.left<r.right && r.top<r.bottom;
}
constexpr RectD intersect(RectD a, RectD b) noexcept {
    return {std::max(a.left,b.left),std::max(a.top,b.top),
            std::min(a.right,b.right),std::min(a.bottom,b.bottom)};
}
constexpr RectD canvas_bounds(CanvasSpace s) noexcept {
    return {0,0,s.width,s.height};
}
inline bool inside(CanvasSpace s,Point p) noexcept {
    return p.x>=0 && p.x<s.width && p.y>=0 && p.y<s.height;
}
inline bool contains(RectD r,Point p) noexcept {
    return p.x>=r.left && p.x<r.right && p.y>=r.top && p.y<r.bottom;
}
// The owner validates the immutable space once before these transforms. Keep
// fractions throughout layout; the renderer alone selects physical samples.
inline Point window_to_logical(CanvasSpace s,Point p) noexcept {
    return {p.x/s.display.client_width*s.width,p.y/s.display.client_height*s.height};
}
inline Point logical_to_window(CanvasSpace s,Point p) noexcept {
    return {p.x/s.width*s.display.client_width,p.y/s.height*s.display.client_height};
}
inline Point logical_to_drawable(CanvasSpace s,Point p) noexcept {
    const double scale=s.display.drawable_height/reference_height;
    return {p.x*scale,p.y*scale};
}
inline bool pick_window(CanvasSpace s,Point client,Point &logical) noexcept {
    if(!valid(s) || !std::isfinite(client.x) || !std::isfinite(client.y) ||
       client.x<0 || client.y<0 || client.x>=s.display.client_width || client.y>=s.display.client_height)return false;
    const auto point=window_to_logical(s,client);
    if(!inside(s,point))return false;
    logical=point;return true;
}
namespace detail {
constexpr double normalized_threshold(double edge) noexcept { return edge*normalized_extent; }
constexpr double normalized_sample(int index,double span) noexcept { return double(index)*span; }
inline int first_sample(double edge,double span) noexcept {
    const auto threshold=normalized_threshold(edge);
    int index=int(std::ceil(threshold/span));
    // Correct rounding on either side of an exact sample boundary using
    // the same predicate as hit testing, including the 65536 sentinel.
    if(index>0 && normalized_sample(index-1,span)>=threshold) --index;
    if(index<normalized_extent && normalized_sample(index,span)<threshold) ++index;
    return index;
}
}
inline bool normalized_hit(CanvasSpace s,int x,int y,RectD bounds) noexcept {
    if(!valid(s) || !valid(bounds) || x<0 || y<0 || x>=normalized_extent || y>=normalized_extent)return false;
    const auto px=detail::normalized_sample(x,s.width),py=detail::normalized_sample(y,s.height);
    return px>=detail::normalized_threshold(bounds.left) && px<detail::normalized_threshold(bounds.right) &&
        py>=detail::normalized_threshold(bounds.top) && py<detail::normalized_threshold(bounds.bottom);
}
inline std::array<int,4> normalized_bounds(CanvasSpace s,RectD r) noexcept {
    if(!valid(s) || !valid(r) || r.left<0 || r.top<0 || r.right>s.width || r.bottom>s.height)return {};
    return {detail::first_sample(r.left,s.width),detail::first_sample(r.top,s.height),
            detail::first_sample(r.right,s.width),detail::first_sample(r.bottom,s.height)};
}

// Authenticated original packets, captured widget bounds and source captions
// use the original coordinate system only at this hardware/game boundary.
// It is independent of the window canvas and never determines native layout.
namespace source {
inline constexpr int width = 640, height = 448;
inline constexpr int normalized_extent = 65536;
inline constexpr int gs_units = 16, gs_origin_x = 1728, gs_origin_y = 1824;
using Point = ::at1::ui_coordinates::Point;
constexpr Point gs_point(std::uint64_t xyz) noexcept {
    return {(double(xyz&0xffffu)/gs_units)-gs_origin_x,
            (double((xyz>>16)&0xffffu)/gs_units)-gs_origin_y};
}

// Retail HUD artwork lives on a 4:3 board inside the modern canvas.
// The final compositor anchors this window-space output to the retained
// scene aperture. No internal-resolution or window-client pixels enter here.
struct HudBoard {
    static constexpr double artwork_width = reference_height*4/3;
    static constexpr double scale_x = artwork_width/width;
    static constexpr double scale_y = reference_height/height;
    CanvasSpace space;
    constexpr double left() const noexcept { return space.width-artwork_width; }
    constexpr double x(double value) const noexcept { return left()+value*scale_x; }
    constexpr double y(double value) const noexcept { return value*scale_y; }
    constexpr RectD project(RectD r) const noexcept {
        return {x(r.left),y(r.top),x(r.right),y(r.bottom)};
    }
    constexpr RectD visible_source() const noexcept {
        return {-left()/scale_x,0,width,height};
    }
};
struct Rect { // half-open logical pixels
    int left{}, top{}, right{}, bottom{};
    bool operator==(const Rect &) const = default;
};
struct AxisDock { Edge edge; int inset16{}; };
struct GroupOffset { int dx16{}, dy16{}; };
struct PixelSpan { std::uint32_t left{},width{}; };
struct CanvasSpan { std::uint32_t left{},width{},logical_x{}; };
struct SamplingPhase { std::uint32_t offset{},projection{}; };
// The legacy wide phase can represent only integer projected displacement.
// Fractional shifts use the existing float chart so odd source placements do
// not lose the wide flag or quantize the indexed sampler independently of ink.
constexpr SamplingPhase sampling_phase(float projected_delta,float scale) noexcept {
    if(scale==camera::wide_x_scale && projected_delta>-1048576.f && projected_delta<1048576.f &&
       float(int(projected_delta))==projected_delta)
        return {std::uint32_t(int(projected_delta)*2)|1u,1u};
    return {std::bit_cast<std::uint32_t>(projected_delta),std::bit_cast<std::uint32_t>(scale)};
}
// Shared raster envelope for a moved canvas or destination snapshot. Inputs
// are projected logical endpoints; padding belongs to the consumer's coverage
// rule, and clipping happens only at the final physical surface.
inline std::optional<PixelSpan> projected_span(double lo,double hi,unsigned logical,unsigned physical,
                                              unsigned clip_left,unsigned clip_right,unsigned padding=0) noexcept {
    if(!logical || !physical || physical>32768 || clip_left>=clip_right || clip_right>physical ||
       !std::isfinite(lo) || !std::isfinite(hi) || !(hi>lo) || padding>1)return {};
    const auto left=std::max(double(clip_left),std::floor(lo*physical/logical)-padding);
    const auto right=std::min(double(clip_right),std::ceil(hi*physical/logical)+padding);
    if(!(right>left))return {};
    return PixelSpan{std::uint32_t(left),std::uint32_t(right-left)};
}
// One final source displacement drives every compatible member of a group.
// Canvas origins stay integral; their fractional sample coverage belongs to
// the projection and is reserved before any group is committed.
struct HorizontalPlacement {
    unsigned physical{};
    float scale{};
    int dx{};
    constexpr float projected_delta() const noexcept {return scale*dx;}
    constexpr SamplingPhase phase() const noexcept {return sampling_phase(projected_delta(),scale);}
    bool valid() const noexcept {
        return physical && physical<=32768 && scale>0.f && scale<=1.f && dx>-1048576 && dx<1048576;
    }
    std::optional<CanvasSpan> canvas(int x,unsigned extent) const noexcept {
        if(!valid() || !extent || extent>width || x<-1048576 || x>1048576)return {};
        const auto moved=x+dx;
        const auto lo=camera::project_x(moved,width,scale),hi=camera::project_x(moved+int(extent),width,scale);
        if(lo<0 || hi>width)return {};
        const auto span=projected_span(lo,hi,width,physical,0,physical);
        return span ? std::optional<CanvasSpan>{{span->left,span->width,std::uint32_t(moved)}} : std::nullopt;
    }
    unsigned canvas_capacity(unsigned extent) const noexcept {
        if(!valid() || !extent || extent>width)return 0;
        // Translation can change floor/ceil phase by one physical sample.
        return std::min(physical,unsigned(std::ceil(double(extent)*scale*physical/width))+1);
    }
    std::optional<PixelSpan> snapshot(double lo,double hi,unsigned padding=1) const noexcept {
        if(!valid())return {};
        return projected_span(lo+projected_delta(),hi+projected_delta(),width,physical,0,physical,padding);
    }
};
// Inputs are half-open GS 12.4, relative to XYOFFSET: the union of a complete
// group and the owning viewport (or a lane inside it) in the same coordinates.
// An undocked axis keeps its authored placement and clipping.
constexpr std::optional<GroupOffset> dock_group(Rect bounds, Rect aperture,
    std::optional<AxisDock> horizontal, std::optional<AxisDock> vertical = {}) noexcept {
    const auto axis = [](int first, int last, int lo, int hi, std::optional<AxisDock> dock) -> std::optional<int> {
        if (first >= last || lo >= hi || first < -65535 || last > 65535 || lo < -65535 || hi > 65535) return {};
        if (!dock) return 0;
        if (dock->edge != Edge::center && dock->inset16 < 0) return {};
        const auto delta = dock_offset(first,last,lo,hi,dock->edge,dock->inset16);
        if (delta < lo-first || delta > hi-last) return {};
        return int(delta); // quantize one group displacement, never its separate layers
    };
    const auto x = axis(bounds.left,bounds.right,aperture.left,aperture.right,horizontal);
    const auto y = axis(bounds.top,bounds.bottom,aperture.top,aperture.bottom,vertical);
    if (!x || !y) return {};
    return GroupOffset{*x,*y};
}
struct Viewport {
    double left{}, top{}, width{}, height{}; // same host units as the event
    std::uint64_t revision{}; // resize/DPI/crop/composition invalidates old hits
    bool operator==(const Viewport &) const = default;
};
inline bool valid(Viewport v) noexcept {
    return v.revision && std::isfinite(v.left) && std::isfinite(v.top) &&
        std::isfinite(v.width) && std::isfinite(v.height) && v.width > 0 && v.height > 0 &&
        std::isfinite(v.left + v.width) && std::isfinite(v.top + v.height) &&
        v.left + v.width > v.left && v.top + v.height > v.top;
}
inline bool inside(Point p) noexcept {
    return p.x >= 0 && p.x < width && p.y >= 0 && p.y < height;
}
// Validate once at the publication/event boundary. Intermediate logical
// positions retain their fraction; a click never rounds onto a neighboring row.
inline Point to_logical(Viewport v, Point p) noexcept {
    return {(p.x - v.left) / v.width * width, (p.y - v.top) / v.height * height};
}
inline Point to_host(Viewport v, Point p) noexcept {
    return {v.left + p.x / width * v.width, v.top + p.y / height * v.height};
}
inline bool pick(Viewport v, Point host, Point &logical) noexcept {
    if (!valid(v) || !std::isfinite(host.x) || !std::isfinite(host.y) ||
        host.x < v.left || host.x >= v.left + v.width ||
        host.y < v.top || host.y >= v.top + v.height) return false;
    const auto result = to_logical(v, host);
    if (!inside(result)) return false;
    logical = result;
    return true;
}
inline bool contains(Rect r, Point p) noexcept {
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}
enum class Anchor : int { center = width / 2, right = width };
// Retain the legacy constexpr helpers for source fixtures; live authoring
// uses the configured chart (or a supplied chart for queued rendering).
constexpr float source_x_scale() noexcept {
    return std::is_constant_evaluated() ? camera::wide_x_scale : camera::active_x_scale();
}
constexpr std::int64_t floor_fixed(double x) noexcept {
    const auto truncated=static_cast<std::int64_t>(x);
    return truncated-(double(truncated)>x);
}
// The legacy pointer maps use quarter units of their input lattice (fixed64
// or fixed96). Quantize the mapped endpoint only at that transport boundary.
constexpr std::int64_t wide_numerator(std::int64_t x, std::int64_t anchor,
                                      float x_scale = source_x_scale()) noexcept {
    return floor_fixed(camera::project_x(4.0*x,8.0*anchor,x_scale));
}
constexpr double wide_x(double x, Anchor anchor = Anchor::center,
                        float x_scale = source_x_scale()) noexcept {
    return camera::project_x(x,2.0*int(anchor),x_scale);
}
constexpr double original_x(double x, Anchor anchor = Anchor::center,
                            float x_scale = source_x_scale()) noexcept {
    return camera::unproject_x(x,2.0*int(anchor),x_scale);
}
// Dock a group at its original left inset in the widened scene. Preserve
// its logical size and use one integer displacement for sprites, ink and input.
constexpr int left_dock_delta(float x_scale = source_x_scale()) noexcept {
    return x_scale>0.f && x_scale<1.f ? int(original_x(0.0,Anchor::center,x_scale)) : 0;
}
constexpr std::int64_t floor_div(std::int64_t value, std::int64_t divisor) noexcept {
    const auto quotient = value / divisor, remainder = value % divisor;
    return quotient - (remainder < 0);
}
constexpr std::int64_t ceil_div(std::int64_t value, std::int64_t divisor) noexcept {
    const auto quotient = value / divisor, remainder = value % divisor;
    return quotient + (remainder > 0);
}
// Quantize only an actual raster/store boundary, never a layout intermediate.
constexpr int wide_floor(int x, Anchor anchor = Anchor::center) noexcept {
    return int(floor_fixed(wide_x(x,anchor)));
}
constexpr int wide_ceil(int x, Anchor anchor = Anchor::center) noexcept {
    return int(-floor_fixed(-wide_x(x,anchor)));
}
constexpr std::uint64_t wide_gs_xyz(std::uint64_t xyz, Anchor anchor = Anchor::center,
                                    float x_scale = source_x_scale()) noexcept {
    const auto x = xyz & 0xffffu;
    const auto pivot = (gs_origin_x + int(anchor)) * gs_units;
    return (xyz & ~std::uint64_t{0xffff}) |
        std::uint64_t(floor_fixed(camera::project_x(double(x),2.0*pivot,x_scale)));
}
// The normalized transport remains [0,65536), including its last fractional
// sample. A safe-area UI uses the same affine as its visible HUD/text packets.
constexpr Viewport normalized_viewport(bool wide, std::uint64_t revision) noexcept {
    const auto x_scale=wide ? source_x_scale() : camera::classic_x_scale;
    return {camera::project_x(0.0,normalized_extent,x_scale), 0.0,
            double(normalized_extent)*x_scale,
            double(normalized_extent), revision};
}
constexpr bool normalized_point(int x, int y) noexcept {
    return x >= 0 && x < normalized_extent && y >= 0 && y < normalized_extent;
}
// Bounds may be integral, quarter-pixel, fixed16, fixed64 after native scene
// projection, or fixed96 for the glyph pen. Cross multiplication keeps
// fractional right/bottom edges exact and excludes them consistently.
constexpr bool normalized_hit(int x, int y, const std::array<int,4> &bounds, int units = 1) noexcept {
    if (!normalized_point(x, y) || (units != 1 && units != 4 && units != 16 && units != 64 && units != 96) ||
        bounds[0] >= bounds[2] || bounds[1] >= bounds[3]) return false;
    const auto px = std::int64_t(x) * width * units, py = std::int64_t(y) * height * units;
    return px >= std::int64_t(bounds[0]) * normalized_extent &&
           px < std::int64_t(bounds[2]) * normalized_extent &&
           py >= std::int64_t(bounds[1]) * normalized_extent &&
           py < std::int64_t(bounds[3]) * normalized_extent;
}
constexpr std::array<int,4> normalized_bounds(const std::array<int,4> &bounds, int units = 1) noexcept {
    if ((units != 1 && units != 4 && units != 16 && units != 64 && units != 96) || bounds[0] < 0 || bounds[1] < 0 ||
        bounds[2] > width * units || bounds[3] > height * units ||
        bounds[0] >= bounds[2] || bounds[1] >= bounds[3]) return {};
    // BOTH endpoints use ceil: n < fractional_right is represented by
    // n < ceil(fractional_right), not floor (which loses the last valid sample).
    return {int(ceil_div(std::int64_t(bounds[0]) * normalized_extent, width * units)),
            int(ceil_div(std::int64_t(bounds[1]) * normalized_extent, height * units)),
            int(ceil_div(std::int64_t(bounds[2]) * normalized_extent, width * units)),
            int(ceil_div(std::int64_t(bounds[3]) * normalized_extent, height * units))};
}
} // namespace source
} // namespace at1::ui_coordinates
