#pragma once
#include "at1_screen_source.hpp"
#include "at1_texture_manager.hpp"
#include <array>
#include <stdexcept>
#include <utility>

namespace ps2::hse_screen {
struct Source {
    const Cpu *cpu{};
    unsigned stack{},actor{};
    screen_source::Draw draw;
    std::array<std::uint32_t,4> color{};
    std::array<bool,4> suppressed{};
};
inline thread_local Source active;
inline Source &current(const Cpu &cpu) {
    if(active.cpu!=&cpu || active.stack!=cpu.r[29].w[0] || active.actor!=cpu.r[18].w[0])
        throw std::logic_error("source HSE shape lost its owner");
    return active;
}
inline void begin(const Cpu &cpu,bool rotated) {
    if(active.cpu)throw std::logic_error("source HSE shape overlapped its predecessor");
    const auto index=cpu.r[rotated?17:22].w[0];
    const auto descriptor=std::uint64_t{at1_texture_manager::descriptors}+
        std::uint64_t{index}*at1_texture_manager::stride;
    if(descriptor>kRamSize-at1_texture_manager::stride)
        throw std::logic_error("invalid source HSE texture");
    auto &source=active;
    source.cpu=&cpu;source.stack=cpu.r[29].w[0];source.actor=cpu.r[18].w[0];
    auto &draw=source.draw;
    draw.topology=rotated?scene_source::WorldTopology::strip:scene_source::WorldTopology::rectangle;
    draw.count=rotated?4:2;draw.textured=true;draw.fog=true;draw.blend=true;
    draw.texture={ld64(unsigned(descriptor)+32),at1_texture_manager::image_source(unsigned(descriptor))};
    draw.texture.palette=at1_texture_manager::palette_source(unsigned(descriptor),draw.texture.tex0);
}
inline void fog(const Cpu &cpu,unsigned vertex,std::uint32_t value) {
    auto &source=current(cpu);
    source.draw.vertices.at(vertex).fog=std::uint8_t(value>>4);
    source.suppressed.at(vertex)=(value&0x8000u)!=0;
}
inline void finish(Cpu &cpu) {
    if(!active.cpu)return; // a resident world object owns the other source branch
    auto source=std::move(current(cpu));active={};
    auto &draw=source.draw;
    std::uint32_t rgba=0;
    for(unsigned i=0;i<4;++i)rgba|=(source.color[i]&255u)<<(8*i);
    for(unsigned i=0;i<draw.count;++i) {
        auto &v=draw.vertices[i];v.x&=65535u;v.y&=65535u;v.u&=16383u;v.v&=16383u;v.rgba=rgba;
    }
    using V=scene_source::WorldMaterialValues;
    draw.material.fields=V::primitive|V::color|V::uv;
    draw.material.primitive_value=draw.count==2?0x176u:0x174u;
    draw.material.color_value=(0x3f800000ull<<32)|rgba;
    const auto &last=draw.vertices[draw.count-1];
    draw.material.uv_value=last.u|(std::uint64_t(last.v)<<16);
    const auto send=screen_source::submit.load(std::memory_order_acquire);
    const auto publish=[&](const screen_source::Draw &shape) {
        if(!send || !send(cpu,shape))throw std::runtime_error("source HSE publication failed");
    };
    if(draw.count==2) {draw.material_only=source.suppressed[1];publish(draw);return;}
    if(!source.suppressed[2] && !source.suppressed[3]) {publish(draw);return;}
    if(source.suppressed[2] && source.suppressed[3]) {draw.material_only=true;publish(draw);return;}
    // The source suppresses a completed triangle, independently of its neighbour.
    const unsigned first=source.suppressed[2]?1:0;
    const auto corners=draw.vertices;
    draw.topology=scene_source::WorldTopology::triangles;draw.count=3;
    std::copy_n(corners.begin()+first,3,draw.vertices.begin());publish(draw);
}
}
