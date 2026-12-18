#pragma once
#include "at1_source_witness.hpp"

#include "at1_effect_graph_cut.hpp"
#include "at1_surface_source.hpp"
#include <array>

namespace ps2::at1_effect_surface_source {
namespace detail {
namespace resources=::at1::surface_resources;
namespace display=::at1::display_resources;
inline void require(bool valid,const char *why) {if(!valid)throw std::runtime_error(why);}

// The complete source owners determine the lifetime and sampling routes;
// the SDK scope binds the exact clear/origin/test policy replaced below.
inline void authenticate() {
    if (!source_witness::matches(source_witness::Proof::effect_surface))
        throw std::runtime_error("Native effect surface source changed");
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
    return {unsigned(width),unsigned(height),display::ColorFormat::rgb8_alpha1,display::DepthFormat::unsigned32};
}
inline resources::Lease existing(const Cpu &c,unsigned frame) {
    const auto found=resources::owners.find(object(frame));
    const auto epoch=scene_source::world_epoch.load(std::memory_order_acquire);
    require(found!=resources::owners.end() && found->second->epoch==epoch && resources::matches_spec(found->second->spec,spec(c)),
        "Native effect surface has no preceding source clear");
    return found->second;
}
inline void publish(Cpu &c,const scene_source::WorldMaterial &value) {
    const auto consume=at1_geometry::world_material.load(std::memory_order_acquire);
    require(consume && consume(c,c.r[4].w[0],value),"Native effect material publication failed");
}
}

// 17B1DC configures and clears the effect's color attachment. Depth is
// retained: the source setup explicitly disables writes to that plane.
inline void clear(Cpu &c) {
    using namespace detail;authenticate();
    const auto shape=spec(c);
    const auto lease=resources::create(object(c.r[29].w[0]),
        scene_source::world_epoch.load(std::memory_order_acquire),shape);
    at1_surface_source::turn({lease,1,{0,0,shape.width,shape.height},{true,0,0},true,false,at1_effect_graph_cut::surface_turn_serial(c,false)});
    publish(c,at1_surface_source::target_material(shape,at1_surface_source::Target::effect));
    c.budget-=275;c.pc=c.r[31].w[0];
}

// 17B348 restores the source display target without another Present. Its
// texture is the just-painted effect lease, independently of r6's policy.
inline void restore_display(Cpu &c) {
    using namespace detail;authenticate();
    at1_surface_source::select_texture(existing(c,c.r[29].w[0]));
    const auto &display=at1_display_source::owner.current();
    require(display && display->epoch==scene_source::world_epoch.load(std::memory_order_acquire) &&
        display->spec==detail::display::SurfaceSpec{640,448,detail::display::ColorFormat::rgb8,
            detail::display::DepthFormat::unsigned16},"Native effect restore has no matching display");
    at1_surface_source::turn({{},1,{}, {},false,true,at1_effect_graph_cut::surface_turn_serial(c,true)});
    publish(c,at1_surface_source::target_material(display->spec,at1_surface_source::Target::display));
    c.budget-=80;c.pc=c.r[31].w[0];
}

// Every writer starts with the selected source attachment.
inline void begin(Cpu &c) {
    using namespace detail;authenticate();
    auto frame=c.r[29].w[0];
    // The zero-angle and mask helpers are children of the source author,
    // not new surface owners. Their exact frames are pinned above.
    if(c.r[31].w[0]==0x17b71c)frame+=208;
    if(c.r[31].w[0]==0x17c4a0)frame+=256;
    at1_surface_source::select_texture(existing(c,frame));
}
} // namespace ps2::at1_effect_surface_source
