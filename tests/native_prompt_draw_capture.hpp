#pragma once
#include "at1_screen_source.hpp"
#include <array>
#include <stdexcept>
#include <vector>

namespace native_prompt_capture {
using Span=std::array<std::uint32_t,8>;
inline std::vector<Span> spans;
inline bool accept=true;
inline bool receive(ps2::Cpu &,const ps2::screen_source::Draw &draw) {
    using Values=ps2::scene_source::WorldMaterialValues;
    if(draw.topology!=ps2::scene_source::WorldTopology::rectangle || draw.count!=2 ||
       draw.textured || !draw.blend || !draw.fixed_uv || draw.context ||
       draw.material.fields!=(Values::primitive|Values::color) ||
       draw.material.primitive_value!=0x146 || draw.material.color_value!=draw.vertices[0].rgba ||
       draw.vertices[0].rgba!=draw.vertices[1].rgba || draw.vertices[0].z!=draw.vertices[1].z)
        throw std::runtime_error("native prompt material/rectangle contract");
    if(!accept)return false;
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    spans.push_back({a.x,a.y,a.z,a.rgba,b.x,b.y,b.z,b.rgba});
    return true;
}
}
