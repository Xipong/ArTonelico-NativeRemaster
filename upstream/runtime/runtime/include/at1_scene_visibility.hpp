#pragma once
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
inline constexpr float horizontal_scale=3.f/4.f;
inline constexpr float horizontal_offset=(1.f-horizontal_scale)/2.f;
inline constexpr float project_x(float source_x,float logical_extent) noexcept {
    return horizontal_scale*source_x+horizontal_offset*logical_extent;
}
inline constexpr std::int64_t x64(std::int32_t projected_x16) noexcept {
    return 3*(std::int64_t{projected_x16}-source_origin_x16)+80*subpixels;
}
enum class Decision { unavailable, outside, visible };
inline constexpr bool reject(Decision decision,bool source_reject) noexcept {
    return decision==Decision::unavailable ? source_reject : decision==Decision::outside;
}
// A strip requires positive pixel coverage. An actor sprite may have a
// point-like left boundary; retain its existing inclusive-left semantics.
inline constexpr bool horizontal(std::int32_t xmin,std::int32_t xmax,
                                 bool inclusive_left=false) noexcept {
    return xmin<=xmax && (inclusive_left ? x64(xmax)>=0 : x64(xmax)>0) &&
           x64(xmin)<logical_width*subpixels;
}
inline constexpr bool vertical(std::int32_t ymin,std::int32_t ymax) noexcept {
    return ymin<ymax && ymax>source_origin_y16 &&
           ymin<source_origin_y16+logical_height*16;
}
inline constexpr bool horizontal_apron(std::int32_t xmin,std::int32_t xmax) noexcept {
    return xmin<=xmax && x64(xmax)>-side_apron*subpixels &&
           x64(xmin)<(logical_width+side_apron)*subpixels;
}
inline constexpr bool overlaps_apron(std::int32_t xmin,std::int32_t xmax,
                                     std::int32_t ymin,std::int32_t ymax) noexcept {
    constexpr auto apron_y16=vertical_apron_numerator*16;
    const auto top=(std::int64_t{ymin}-source_origin_y16)*vertical_apron_denominator;
    const auto bottom=(std::int64_t{ymax}-source_origin_y16)*vertical_apron_denominator;
    return horizontal_apron(xmin,xmax) && ymax>=ymin && bottom>-apron_y16 &&
           top<logical_height*16*vertical_apron_denominator+apron_y16;
}
struct Bounds {
    std::int32_t xmin{},xmax{},ymin{},ymax{};
    constexpr Decision early_decision() const noexcept {
        if(xmin>xmax || ymin>ymax) return Decision::unavailable;
        return overlaps_apron(xmin,xmax,ymin,ymax)?Decision::visible:Decision::outside;
    }
    constexpr bool has_area() const noexcept { return xmin<xmax && ymin<ymax; }
    constexpr bool visible() const noexcept {
        return has_area() && horizontal(xmin,xmax) && vertical(ymin,ymax);
    }
};
}
