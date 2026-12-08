#pragma once

#include "at1_effect_graph_cut.hpp"
#include "at1_surface_source.hpp"
#include <array>

namespace ps2::at1_effect_surface_source {
namespace detail {
namespace resources=::at1::surface_resources;
namespace display=::at1::display_resources;
using Context=scene_source::WorldMaterialContext;
using Values=scene_source::WorldMaterialValues;
inline void require(bool valid,const char *why) {if(!valid)throw std::runtime_error(why);}

// The complete source owners determine the lifetime and sampling routes;
// the SDK scope binds the exact clear/origin/test policy replaced below.
inline void authenticate() {
    constexpr auto proof=source_memory_revision::Proof::effect_surface;
    constexpr std::array<std::array<unsigned,3>,2> code{{
        {0x1799b0,0x29ac,0x17cb642f},{0x33d6e0,0x2f0,0x547a48b1}}};
    static_assert([=] {
        for(const auto &s:code) {
            if(!source_memory_revision::covers_code(proof,s[0],s[1]))return false;
        }
        return true;
    }());
    static_assert(source_memory_revision::covers_data(proof,0x9a0b30,0x48));
    static source_memory_revision::CachedCheck check;
    require(check.matches(source_memory_revision::revision(ram_identity(),proof),[&] {
        for(const auto &[first,bytes,expected]:code) {
            unsigned hash=2166136261u;
            for(unsigned i=0;i<bytes;++i)hash=(hash^PS2_RAM[first+i])*16777619u;
            if(hash!=expected)return false;
        }
        unsigned data=2166136261u;
        for(unsigned i=0;i<0x48;++i)data=(data^PS2_RAM[0x9a0b30+i])*16777619u;
        return data==0x257d0d02;
    }),"Native effect surface source changed");
}
inline std::uint64_t object(unsigned frame) {
    require(frame && !(frame&15u) && frame<=kRamSize-256,"Native effect surface frame is invalid");
    // A scratch surface belongs to this source invocation. Nested authors
    // have different frames; queued commands retain the immutable lease.
    return (std::uint64_t{0x17b1dc}<<32)|frame;
}
inline display::SurfaceSpec spec(const Cpu &c) {
    const auto gp=c.r[28].w[0];
    require(gp>=26614 && gp<=kRamSize,"Native effect dimensions exceed RAM");
    const auto width=std::int16_t(ld16(gp-26614)),height=std::int16_t(ld16(gp-26612));
    require(width>0 && height>0 && width<=2048 && height<=2048,"Native effect dimensions are invalid");
    return {unsigned(width),unsigned(height),display::ColorFormat::rgba5551,display::DepthFormat::unsigned32};
}
inline resources::Lease existing(const Cpu &c,unsigned frame) {
    const auto found=resources::owners.find(object(frame));
    const auto epoch=scene_source::world_epoch.load(std::memory_order_acquire);
    require(found!=resources::owners.end() && found->second->epoch==epoch && found->second->spec==spec(c),
        "Native effect surface has no preceding source clear");
    return found->second;
}
inline void turn(const resources::Turn &value) {
    const auto consume=resources::consumer.load(std::memory_order_acquire);
    require(resources::valid(value) && consume && consume(value),"Native effect target publication failed");
}
inline void publish(Cpu &c,const scene_source::WorldMaterial &value) {
    const auto consume=at1_geometry::world_material.load(std::memory_order_acquire);
    require(consume && consume(c,c.r[4].w[0],value),"Native effect material publication failed");
}
inline scene_source::WorldMaterial inherited_policy(bool offscreen) {
    scene_source::WorldMaterial result;
    auto &v=result.values;
    v.fields=Values::color_clamp|Values::dither;
    v.color_clamp_value=1;v.dither_value=offscreen;
    return result;
}
inline scene_source::WorldMaterial target_material(display::SurfaceSpec s,bool offscreen) {
    auto result=inherited_policy(offscreen);auto &out=result.values.contexts[0];
    out.fields=Context::origin|Context::scissor|Context::color_policy|Context::depth_policy|Context::test;
    out.origin_value=((2048ull-s.height/2)*16<<32)|((2048ull-s.width/2)*16);
    out.scissor_value=(std::uint64_t(s.width-1)<<16)|(std::uint64_t(s.height-1)<<48);
    out.color_value=std::uint64_t(offscreen?2u:1u)<<24;
    out.depth_value=offscreen?(1ull<<32):(10ull<<24);
    out.test_value=offscreen?0x30000:0x50000;
    return result;
}
}

// 17B1DC configures and clears the effect's color attachment. Depth is
// retained: the source setup explicitly disables writes to that plane.
inline void clear(Cpu &c) {
    using namespace detail;authenticate();
    if(at1_effect_graph_cut::clear_owned(c)) {
        // The admitted graph already owns its private target and clear.
        // Its public inherited policies survive, without exposing a private
        // attachment as a global resource or repeating a clear/draw.
        auto material=inherited_policy(true);
        material.values.contexts[0].fields=Context::test;
        material.values.contexts[0].test_value=0x30000;publish(c,material);
        at1_effect_graph_cut::detail::record(&at1_effect_graph_cut::detail::WriterCounts::clears);
    } else {
        const auto shape=spec(c);
        const auto lease=resources::create(object(c.r[29].w[0]),
            scene_source::world_epoch.load(std::memory_order_acquire),shape);
        turn({lease,1,{0,0,shape.width,shape.height},{true,0,0},true,false});
        publish(c,target_material(shape,true));
    }
    c.budget-=275;c.pc=c.r[31].w[0];
}

// 17B348 restores the source display target without another Present. Its
// texture is the just-painted effect lease, independently of r6's policy.
inline void restore_display(Cpu &c) {
    using namespace detail;authenticate();
    if(!at1_effect_graph_cut::restore_owned(c))
        at1_surface_source::select_texture(existing(c,c.r[29].w[0]));
    const auto &display=at1_display_source::owner.current();
    require(display && display->epoch==scene_source::world_epoch.load(std::memory_order_acquire) &&
        display->spec==detail::display::SurfaceSpec{640,448,detail::display::ColorFormat::rgb8,
            detail::display::DepthFormat::unsigned16},"Native effect restore has no matching display");
    turn({{},1,{}, {},false,true});publish(c,target_material(display->spec,false));
    c.budget-=80;c.pc=c.r[31].w[0];
}

// Return true only for geometry already submitted by a complete native
// graph. Every other route proceeds through the same native source writers.
inline bool begin(Cpu &c,unsigned kind) {
    using namespace detail;authenticate();
    require(kind<4,"Native effect surface kind is invalid");
    if(at1_effect_graph_cut::surface_owned(c,kind)) {
        c.pc=c.r[31].w[0];
        at1_effect_graph_cut::detail::record(&at1_effect_graph_cut::detail::WriterCounts::surface_instances);
        return true;
    }
    auto frame=c.r[29].w[0];
    // The zero-angle and mask helpers are children of the source author,
    // not new surface owners. Their exact frames are pinned above.
    if(c.r[31].w[0]==0x17b71c)frame+=208;
    if(c.r[31].w[0]==0x17c4a0)frame+=256;
    at1_surface_source::select_texture(existing(c,frame));
    return false;
}
} // namespace ps2::at1_effect_surface_source
