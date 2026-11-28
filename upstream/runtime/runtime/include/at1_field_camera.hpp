#pragma once
// Field camera publications from the five authenticated unit_0028 builders.
// Their temporary camera-world matrix is the source of pose; context +144
// is a separate projection and is never decomposed to invent a camera.
#include "at1_atlas_dma.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include <array>
#include <cstring>

namespace ps2::field_camera {
struct Publication {
    unsigned context{}, source{};
    scene_source::Camera camera{};
};
inline std::array<Publication,16> cameras{};
inline std::uint64_t producer_epoch{}, publication_serial{};
inline std::uint32_t generation_serial{};
inline unsigned next{};
inline bool span(unsigned p,unsigned n) noexcept {return p && p<=kRamSize-n;}
inline bool current_epoch() noexcept {
    const auto id=atlas_dma::epoch.load(std::memory_order_relaxed);
    if(!id || id>UINT32_MAX)return false;
    if(producer_epoch!=id) {
        producer_epoch=id;cameras={};generation_serial=next=0;
    }
    return true;
}
inline void cut(unsigned source) noexcept {
    if(!current_epoch())return;
    for(auto &p:cameras) if(p.source==source)p.camera.generation=0;
}

inline void cut_yaw(const Cpu &cpu) noexcept {
    if(cpu.r[31].w[0]!=0x1a2994u)cut(cpu.r[4].w[0]);
}

// Check the captured source against the actual view using the original
// 341D88 multiply/add/subtract grouping, then the field owner's EE bias
// additions. This is once per camera publication, never per draw/vertex.
inline bool source_view(const Cpu &cpu,const scene_source::Camera &camera) noexcept {
    Vu0Regs v{};
    std::memcpy(&v.vf[5],camera.eye.data(),16);
    v.vf[4].w[3]=v.vf[5].w[3];
    v.vf[9]=v.vf[4];
    scene_source::Matrix expected{};
    for(unsigned column=0;column<3;++column) {
        for(unsigned row=0;row<3;++row)
            std::memcpy(&v.vf[6+column].w[row],&camera.axes[row][column],4);
        std::memcpy(expected[column].data(),&v.vf[6+column],16);
    }
    vu::mulabc4<0>(v,14,6,v.vf[5].w[0]);
    vu::maddabc4<0>(v,14,7,v.vf[5].w[1]);
    vu::maddbc4<0>(v,14,4,8,v.vf[5].w[2]);
    vu::sub4<1>(v,14,4,9,4);
    auto fcr=cpu.fcr31;
    for(unsigned axis=0;axis<2;++axis) {
        std::uint32_t bias;std::memcpy(&bias,&camera.bias_zoom[axis],4);
        v.vf[4].w[axis]=fp::ee::add(fcr,v.vf[4].w[axis],bias);
    }
    std::memcpy(expected[3].data(),&v.vf[4],16);
    return !std::memcmp(expected.data(),camera.view.data(),sizeof expected);
}

inline void publish(const Cpu &cpu,unsigned context,unsigned source,unsigned world,bool cut=false) noexcept {
    if(g_watch_on || (context&15u) || (source&15u) || (world&15u) ||
       !span(context,1184) || !span(source,264) || !span(world,64) || !current_epoch())return;
    const auto overlaps=[](unsigned a,unsigned n,unsigned b,unsigned m){return a<b+m && b<a+n;};
    if(overlaps(context,1184,source,264) || overlaps(context,1184,world,64) || overlaps(source,264,world,64))return;
    scene_source::Camera value;
    value.identity=(std::uint64_t(context)<<32)|source;
    std::memcpy(value.view.data(),PS2_RAM+context+80,sizeof value.view);
    std::memcpy(value.projection.data(),PS2_RAM+context+144,sizeof value.projection);
    std::memcpy(value.axes.data(),PS2_RAM+world,sizeof value.axes);
    std::memcpy(value.eye.data(),PS2_RAM+world+48,sizeof value.eye);
    std::memcpy(value.bias_zoom.data(),PS2_RAM+source+128,8);
    std::memcpy(&value.bias_zoom[2],PS2_RAM+source+232,4);
    if(!scene_source::finite(value.view) || !scene_source::finite(value.projection) ||
       !scene_source::finite(value.axes) || !scene_source::finite(value.eye) ||
       !scene_source::finite(value.bias_zoom) || value.eye[3]!=1.f ||
       value.axes[0][3]!=0.f || value.axes[1][3]!=0.f || value.axes[2][3]!=0.f ||
       !source_view(cpu,value))return;
    Publication *slot=nullptr;
    for(auto &p:cameras) if(p.context==context){slot=&p;break;}
    if(!slot) for(auto &p:cameras) if(!p.context){slot=&p;break;}
    if(!slot)slot=&cameras[next++%cameras.size()];
    value.generation=slot->context==context && slot->source==source && !cut ? slot->camera.generation : 0;
    if(!value.generation) {
        if(generation_serial==UINT32_MAX)return;
        value.generation=(producer_epoch<<32)|++generation_serial;
    }
    if(publication_serial==UINT64_MAX)return;
    value.sample=++publication_serial;
    *slot={context,source,value};
}

inline const scene_source::Camera *find(unsigned context) noexcept {
    if(g_watch_on || !current_epoch() || generation_serial==UINT32_MAX ||
       publication_serial==UINT64_MAX || !span(context,208))return nullptr;
    for(const auto &p:cameras) if(p.context==context && p.camera.generation &&
        !std::memcmp(p.camera.view.data(),PS2_RAM+context+80,sizeof p.camera.view) &&
        !std::memcmp(p.camera.projection.data(),PS2_RAM+context+144,sizeof p.camera.projection))return &p.camera;
    return nullptr;
}
// The ordinary field draw composes this exact world-to-clip matrix once
// with the retail VU grouping. Picking can consume the matching camera
// sample directly, not the per-object draw basis stored at context +208.
using WorldMatrix = std::array<float,16>;
struct WorldProjection {
    unsigned context{};
    std::uint64_t generation{}, sample{};
    WorldMatrix matrix{};
};
inline WorldProjection world_projection{};

inline void publish_world_projection(unsigned context) noexcept {
    world_projection.context=0;
    const auto *camera=find(context);
    if(!camera || !span(context,1024) || (context&15u))return;
    std::memcpy(world_projection.matrix.data(),PS2_RAM+context+960,sizeof(WorldMatrix));
    world_projection.generation=camera->generation;
    world_projection.sample=camera->sample;
    world_projection.context=context;
}

inline const WorldMatrix *world_matrix(unsigned context) noexcept {
    const auto &p=world_projection;
    if(!context || p.context!=context || !span(context,1024))return nullptr;
    const auto *camera=find(context);
    if(!camera || p.generation!=camera->generation || p.sample!=camera->sample ||
       std::memcmp(p.matrix.data(),PS2_RAM+context+960,sizeof p.matrix))return nullptr;
    return &p.matrix;
}
} // namespace ps2::field_camera
