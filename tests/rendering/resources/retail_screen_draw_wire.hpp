#pragma once
#include "at1_screen_source.hpp"
#include <type_traits>

// Host-local handoff between the real retail source differential and GPU pixel
// witness. No transport tags, addresses, pointers, Canvas or HUD state are sent.
namespace retail_screen_wire {
struct FileHeader {std::uint32_t version,count;};
struct Record {
    std::uint32_t count{},context{},topology{},flags{};
    std::array<ps2::screen_source::Vertex,4> vertices{};
    at1::hud_source::TextureSource texture{};
    ps2::scene_source::WorldMaterialValues material{};
};
static_assert(std::is_trivially_copyable_v<Record>);
inline Record encode(const ps2::screen_source::Draw &draw) {
    return {draw.count,draw.context,unsigned(draw.topology),
            unsigned(draw.smooth)|(unsigned(draw.textured)<<1)|(unsigned(draw.fog)<<2)|
            (unsigned(draw.blend)<<3)|(unsigned(draw.antialias)<<4)|(unsigned(draw.fixed_uv)<<5),
            draw.vertices,draw.texture,draw.material};
}
inline ps2::screen_source::Draw decode(const Record &record) {
    ps2::screen_source::Draw draw;
    draw.count=record.count;draw.context=record.context;
    draw.topology=ps2::scene_source::WorldTopology(record.topology);
    draw.smooth=record.flags&1;draw.textured=record.flags&2;draw.fog=record.flags&4;
    draw.blend=record.flags&8;draw.antialias=record.flags&16;draw.fixed_uv=record.flags&32;
    draw.vertices=record.vertices;draw.texture=record.texture;draw.material=record.material;
    return draw;
}
} // namespace retail_screen_wire
