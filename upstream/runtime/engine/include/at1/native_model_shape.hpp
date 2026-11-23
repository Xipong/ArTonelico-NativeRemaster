#pragma once

#include "at1/effect_author.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace at1::native_model {

using LocalPosition = std::array<float,3>;
using LocalToClip = std::array<std::array<float,4>,4>;
using Tint = std::array<float,4>;

struct LocalCorner {
    LocalPosition position{};
    std::array<float,2> uv{};
};
struct TriangleList {
    // Three ordered corners per triangle; duplicate positions are intentional.
    std::vector<LocalCorner> corners;
};

namespace detail {
inline std::uint32_t read_u32(std::span<const std::uint8_t> data, std::size_t offset) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i != 4; ++i)
        value |= std::uint32_t(data[offset+i]) << (8*i);
    return value;
}
inline float read_f32(std::span<const std::uint8_t> data, std::size_t offset) {
    static_assert(sizeof(float) == sizeof(std::uint32_t) && std::numeric_limits<float>::is_iec559);
    return std::bit_cast<float>(read_u32(data,offset));
}
inline bool unit(float value) { return value >= 0.f && value <= 1.f; }
}

// One authored geometry descriptor (+8 low 3 bits = primitive kind, +12 =
// count) and four planar streams of count 16-byte vectors. EE 0x337710 groups
// kind 3 into independent triples; 0x33B928..0x33B994 gives the four strides.
// Standard bank slot 4 (upload 0x3E0FF0) loads local XYZ with implicit W=1
// (VU PC 0x0330), and STQ from plane 2 (0x03E8). Only normalized ST with Q=1
// is supported: supply ST without pre-dividing by position W (0x0438 did that
// in the old path; native perspective interpolation now does it). General
// projective coordinates (varying source Q) need a different vertex contract.
inline std::optional<TriangleList> decode_shape_triangles(std::span<const std::uint8_t> shape) {
    constexpr std::size_t descriptor_size = 16, stride = 16, plane_count = 4;
    constexpr auto triangle_list_kind = 3u;
    if (shape.size() < descriptor_size || (detail::read_u32(shape,8) & 7u) != triangle_list_kind)
        return {};
    const std::size_t count = detail::read_u32(shape,12);
    const auto bytes = shape.size() - descriptor_size;
    constexpr auto bytes_per_corner = stride * plane_count;
    if (!count || count%3 || count != bytes/bytes_per_corner || bytes%bytes_per_corner)
        return {};

    TriangleList result;
    result.corners.reserve(count);
    for (std::size_t i = 0; i != count; ++i) {
        LocalCorner corner;
        const auto position = descriptor_size + stride*i;
        for (std::size_t axis = 0; axis != corner.position.size(); ++axis)
            corner.position[axis] = detail::read_f32(shape,position + 4*axis);
        const auto stq = position + 2*stride*count;
        corner.uv = {detail::read_f32(shape,stq),detail::read_f32(shape,stq+4)};
        if (!std::ranges::all_of(corner.position, [](float value) { return std::isfinite(value); }) ||
            !std::ranges::all_of(corner.uv, detail::unit) || detail::read_f32(shape,stq+8)!=1.f)
            return {};
        result.corners.push_back(corner);
    }
    return result;
}

// The scene owner supplies the combined model/view/projection matrix (four row
// dot-products against [x,y,z,1]). Keep signed homogeneous W; the consumer owns
// clip-volume clipping and perspective division. The material owns the tint.
inline std::optional<effect_author::MeshGeometry> project_triangles(
    const TriangleList &model, const LocalToClip &local_to_clip) {
    if (model.corners.empty() || model.corners.size()%3 ||
        model.corners.size() > std::numeric_limits<std::uint32_t>::max())
        return {};
    for (const auto &row : local_to_clip)
        if (!std::ranges::all_of(row, [](float value) { return std::isfinite(value); }))
            return {};

    effect_author::MeshGeometry output;
    output.vertices.reserve(model.corners.size());
    output.indices.reserve(model.corners.size());
    for (const auto &corner : model.corners) {
        if (!std::ranges::all_of(corner.uv, detail::unit))
            return {};
        std::array<float,4> clip{};
        for (std::size_t i = 0; i != clip.size(); ++i) {
            const auto &row = local_to_clip[i];
            const double value = double(row[0])*corner.position[0] + double(row[1])*corner.position[1] +
                                 double(row[2])*corner.position[2] + row[3];
            constexpr double max = std::numeric_limits<float>::max();
            if (!(value >= -max && value <= max))
                return {};
            clip[i] = static_cast<float>(value);
        }
        if (std::ranges::all_of(clip, [](float value) { return value==0.f; }))
            return {};
        output.indices.push_back(static_cast<std::uint32_t>(output.vertices.size()));
        output.vertices.push_back({clip,corner.uv});
    }
    return output;
}

struct ShapeDraw {
    effect_author::Image neutral_image;
    effect_author::MeshDraw draw;
};

// One resolved pre-relocation Shape mesh chunk, not a whole model file. The
// caller owns resource traversal and supplies its original selected Micro bank
// slot. Admit only the direct, one-material, one-triangle-list layout of the
// standard bank-4 untextured resource: no material/texture indirection, no
// auxiliary node or pipeline records. The 0x33B800/0x33B888/0x33B8F8 accessors
// locate the draw data, geometry and optional four-vector coefficient block.
// EE 0x337B4C binds the block to q24; VU 0x0698/0x06B8 consume q24 RGB as a
// coefficient of the lit color, and W survives as vertex alpha. Present it as
// an unlit source tint, NOT the result of the source lighting equation. Native
// source-over/depth-write is the preview policy, not a reconstruction of blend
// registers. The white texel is a neutral carrier required by MeshDraw, not a
// retail texture. No generated DMA/VIF data is passed in.
inline std::optional<ShapeDraw> build_untextured_shape_draw(
    std::span<const std::uint8_t> chunk, unsigned standard_bank_slot, const LocalToClip &local_to_clip,
    effect_author::SurfaceId target, std::uint16_t image_ordinal, std::uint64_t image_generation) {
    constexpr std::size_t qword = 16, descriptor_offset = 10*qword;
    if (standard_bank_slot!=4 || chunk.size()<descriptor_offset+qword || chunk.size()%qword)
        return {};
    const auto field = [&](std::size_t vector, unsigned lane) { return detail::read_u32(chunk,vector*qword+lane*4); };
    const auto is = [&](std::size_t vector, const std::array<std::uint32_t,4> &expected) {
        for (unsigned lane=0; lane!=4; ++lane)
            if (field(vector,lane)!=expected[lane]) return false;
        return true;
    };
    // Common chunk header, null link, direct one-record count, then one draw
    // group whose extent consumes the chunk. Selector/texture/packet fields
    // must be absent; the sole coefficient record is four qwords long.
    if (field(0,0)!=0x00030101 || field(0,2)!=0 || field(0,3)!=chunk.size()/qword ||
        !is(1,{0,0,0,1}) || field(2,0)!=0 || field(2,1)!=(chunk.size()-3*qword)/4 ||
        field(2,2)!=0 || field(2,3)!=1 || !is(3,{0,1,0,0}) ||
        !is(4,{0,0,0,4}) || !is(5,{0,0,0,0}))
        return {};
    const auto shape = chunk.subspan(descriptor_offset);
    // Group extent is in words and there are four x 16-byte streams. Reject
    // other Shape mode bits instead of repurposing unknown pipeline variants.
    if (field(10,0)!=0 || field(10,1)!=(shape.size()-qword)/4 || field(10,2)!=0x8000180b)
        return {};

    Tint tint{};
    for (unsigned lane=0; lane!=4; ++lane) {
        const float coefficient = detail::read_f32(chunk,6*qword+4*lane);
        const float scale = lane==3 ? 128.f : 255.f;
        if (!(coefficient>=0.f && coefficient<=scale))
            return {};
        tint[lane] = coefficient / scale;
    }
    const auto triangles = decode_shape_triangles(shape);
    if (!triangles)
        return {};
    auto geometry = project_triangles(*triangles,local_to_clip);
    if (!geometry)
        return {};

    static const auto white = std::make_shared<const effect_author::RgbaImage>(
        effect_author::RgbaImage{1,1,{{255,255,255,255}}});
    ShapeDraw output;
    output.neutral_image = {image_ordinal,white,image_generation,false};
    output.draw.target = target;
    output.draw.image = image_ordinal;
    output.draw.count = static_cast<std::uint32_t>(geometry->indices.size());
    output.draw.geometry = std::make_shared<const effect_author::MeshGeometry>(std::move(*geometry));
    output.draw.material.tint = tint;
    output.draw.material.depth_write = true;
    return output;
}

} // namespace at1::native_model
