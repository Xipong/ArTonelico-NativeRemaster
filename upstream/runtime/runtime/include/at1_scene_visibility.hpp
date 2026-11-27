#pragma once
#include "at1_camera_projection.hpp"
#include <cstdint>

// Native visibility in the common GS projection domain. This is a decision
// about a source candidate, not an ownership receipt for a packet or draw.
namespace ps2::at1_scene_visibility {
inline constexpr int logical_width=640, logical_height=448, subpixels=64;
inline constexpr int source_origin_x16=1728*16, source_origin_y16=1824*16;
// Early traversal may admit an apron larger than the visible raster. The
// aperture is the same policy for clip, decor and model bounds, not a second
// screen transform or per-object exception.
inline constexpr int side_apron=64;
inline constexpr int vertical_apron_numerator=logical_height*8;
inline constexpr int vertical_apron_denominator=45;
inline constexpr float project_x(float source_x,float logical_extent,
                                 float x_scale=::at1::camera::wide_x_scale) noexcept {
    return static_cast<float>(::at1::camera::project_x(source_x,logical_extent,x_scale));
}
// Arbitrary aspect ratios can land between 1/64-pixel samples. Do not round
// before testing either edge of the raster or its conservative guard band.
inline constexpr double x64(std::int32_t projected_x16,
                            float x_scale=::at1::camera::wide_x_scale) noexcept {
    return ::at1::camera::project_x((double(projected_x16)-source_origin_x16)*(subpixels/16),
                                    logical_width*subpixels,x_scale);
}
enum class Decision { unavailable, outside, visible };
inline constexpr bool reject(Decision decision,bool source_reject) noexcept {
    return decision==Decision::unavailable ? source_reject : decision==Decision::outside;
}
// A strip requires positive pixel coverage. An actor sprite may have a
// point-like left boundary; retain its existing inclusive-left semantics.
inline constexpr bool horizontal(std::int32_t xmin,std::int32_t xmax,
                                 bool inclusive_left=false,
                                 float x_scale=::at1::camera::wide_x_scale) noexcept {
    if (xmin>xmax) return false;
    const auto right=x64(xmax,x_scale);
    return (inclusive_left ? right>=0 : right>0) && x64(xmin,x_scale)<logical_width*subpixels;
}
inline constexpr bool vertical(std::int32_t ymin,std::int32_t ymax) noexcept {
    return ymin<ymax && ymax>source_origin_y16 &&
           ymin<source_origin_y16+logical_height*16;
}
inline constexpr bool horizontal_apron(std::int32_t xmin,std::int32_t xmax,
                                       float x_scale=::at1::camera::wide_x_scale) noexcept {
    return xmin<=xmax && x64(xmax,x_scale)>-side_apron*subpixels &&
           x64(xmin,x_scale)<(logical_width+side_apron)*subpixels;
}
inline constexpr bool overlaps_apron(std::int32_t xmin,std::int32_t xmax,
                                     std::int32_t ymin,std::int32_t ymax,
                                     float x_scale=::at1::camera::wide_x_scale) noexcept {
    constexpr auto apron_y16=vertical_apron_numerator*16;
    const auto top=(std::int64_t{ymin}-source_origin_y16)*vertical_apron_denominator;
    const auto bottom=(std::int64_t{ymax}-source_origin_y16)*vertical_apron_denominator;
    return horizontal_apron(xmin,xmax,x_scale) && ymax>=ymin && bottom>-apron_y16 &&
           top<logical_height*16*vertical_apron_denominator+apron_y16;
}
struct Bounds {
    std::int32_t xmin{},xmax{},ymin{},ymax{};
    constexpr Decision early_decision(float x_scale=::at1::camera::wide_x_scale) const noexcept {
        if(xmin>xmax || ymin>ymax) return Decision::unavailable;
        return overlaps_apron(xmin,xmax,ymin,ymax,x_scale)?Decision::visible:Decision::outside;
    }
    constexpr bool has_area() const noexcept { return xmin<xmax && ymin<ymax; }
    constexpr bool visible(float x_scale=::at1::camera::wide_x_scale) const noexcept {
        return has_area() && horizontal(xmin,xmax,false,x_scale) && vertical(ymin,ymax);
    }
};
}
