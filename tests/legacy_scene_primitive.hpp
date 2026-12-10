#pragma once

// Original fixture words remain independent input data. Only this test boundary
// knows their retired transport layout; production receives typed geometry.
#include "render/gpu/native_raster_shape.hpp"

#include <bit>
#include <span>
#include <stdexcept>
#include <vector>

namespace ps2::renderer::gpu::fixture_data {

inline constexpr std::size_t kLegacySceneWords=28;
using LegacyScenePrimitive=std::array<std::uint32_t,kLegacySceneWords>;

inline hw::ScenePrimitive scene_primitive(std::span<const std::uint32_t,kLegacySceneWords> r) {
    using Shape=hw::ScenePrimitive;
    const auto value=[&](unsigned i){return std::bit_cast<float>(r[i]);};
    Shape result{};
    switch(r[1]&255u) {
    case 0:
        result.geometry=Shape::Triangle{{Shape::XY{value(4),value(5)},
            Shape::XY{value(6),value(7)},Shape::XY{value(8),value(9)}}};
        break;
    case 1:
        result.geometry=Shape::Rectangle{{value(4),value(5)},{value(6),value(7)}};
        break;
    case 2:
        result.geometry=Shape::Line{{value(4),value(5)},{value(6),value(7)},r[8]};
        break;
    case 3:
        result.geometry=Shape::Point{{std::bit_cast<std::int32_t>(r[4]),std::bit_cast<std::int32_t>(r[5])}};
        break;
    default:
        throw std::invalid_argument("unknown legacy fixture primitive");
    }
    for(unsigned corner=0;corner<3;++corner) {
        result.rgba[corner]=r[12+corner];
        result.fog[corner]=std::uint8_t(r[11]>>(8*corner));
        for(unsigned axis=0;axis<3;++axis)result.stq[corner][axis]=value(15+3*corner+axis);
    }
    result.depth=r[24];
    result.depth_delta={value(25),value(26)};
    result.material=r[0];result.provenance=r[1]&~255u;
    result.bounds={std::uint16_t(r[2]),std::uint16_t(r[2]>>16),
                   std::uint16_t(r[3]),std::uint16_t(r[3]>>16)};
    return result;
}

inline std::vector<hw::ScenePrimitive> scene_primitives(std::span<const std::uint32_t> words) {
    if(words.size()%kLegacySceneWords)throw std::invalid_argument("incomplete legacy fixture primitive");
    std::vector<hw::ScenePrimitive> result;
    result.reserve(words.size()/kLegacySceneWords);
    for(std::size_t i=0;i<words.size();i+=kLegacySceneWords)
        result.push_back(scene_primitive(std::span<const std::uint32_t,kLegacySceneWords>{words.data()+i,kLegacySceneWords}));
    return result;
}

inline std::vector<hw::ScenePrimitive> scene_primitives(std::span<const LegacyScenePrimitive> records) {
    std::vector<hw::ScenePrimitive> result;
    result.reserve(records.size());
    for(const auto &record:records)result.push_back(scene_primitive(record));
    return result;
}

} // namespace ps2::renderer::gpu::fixture_data
