#pragma once

#include "at1_display_source.hpp"
#include "at1_screen_source.hpp"
#include "at1_surface_resources.hpp"
#include <memory>
#include <stdexcept>

namespace ps2::at1_surface_source {
// A capture and an effect have distinct source color policies even though
// their offscreen textures have the same physical format.
enum class Target : unsigned { display=1, effect=2, capture=10 };
inline scene_source::WorldMaterial target_material(::at1::display_resources::SurfaceSpec shape,Target target) {
    using Context=scene_source::WorldMaterialContext;
    using Values=scene_source::WorldMaterialValues;
    const bool offscreen=target!=Target::display;
    scene_source::WorldMaterial value;auto &out=value.values.contexts[0];
    value.values.fields=Values::color_clamp|Values::dither;
    value.values.color_clamp_value=1;value.values.dither_value=offscreen;
    out.fields=Context::origin|Context::scissor|Context::color_policy|Context::depth_policy|Context::test;
    out.origin_value=((2048ull-shape.height/2)*16<<32)|((2048ull-shape.width/2)*16);
    out.scissor_value=(std::uint64_t(shape.width-1)<<16)|(std::uint64_t(shape.height-1)<<48);
    out.color_value=std::uint64_t(target)<<24;
    out.depth_value=offscreen?(1ull<<32):(10ull<<24);
    out.test_value=offscreen?0x30000:0x50000;
    return value;
}
inline void turn(const ::at1::surface_resources::Turn &value) {
    const auto consume=::at1::surface_resources::consumer.load(std::memory_order_acquire);
    if(!::at1::surface_resources::valid(value) || !consume || !consume(value))
        throw std::runtime_error("Native surface target publication failed");
}

// This is the source author's explicit texture selection. A raw texture word
// carries sampling policy only; it cannot discover or authorize a surface.
struct Snapshot { std::uint64_t surface{}; };
struct Selection {
    std::uint64_t surface{},epoch{};
    std::shared_ptr<const void> lease;
    ::at1::surface_resources::Lease offscreen;
};
inline Selection selected;

inline void clear() noexcept {selected={};}
inline Snapshot snapshot() noexcept {return {selected.surface};}
inline void select_texture(std::uint64_t surface,std::shared_ptr<const void> lease) {
    if(!surface || !lease)throw std::invalid_argument("Native surface texture has no owner");
    selected={surface,scene_source::world_epoch.load(std::memory_order_acquire),std::move(lease),{}};
}
inline void select_texture(const ::at1::surface_resources::Lease &lease) {
    if(!lease || !::at1::surface_resources::valid(*lease) ||
       lease->epoch!=scene_source::world_epoch.load(std::memory_order_acquire))
        throw std::invalid_argument("Native surface texture owner is stale");
    select_texture(lease->color.value,lease);
    selected.offscreen=lease;
}
// Called only after the display and offscreen resource tables have restored
// their identities for the new RAM epoch. Lookup is a cold state boundary.
inline void restore(Snapshot saved) {
    clear();
    if(!saved.surface)return;
    for(const auto &[object,lease] : ::at1::surface_resources::owners) {
        (void)object;
        if(lease->color.value==saved.surface) {select_texture(lease);return;}
    }
    const auto &display=at1_display_source::owner.current();
    if(display && display->epoch==scene_source::world_epoch.load(std::memory_order_acquire))
        for(const auto color:display->colors)if(color.value==saved.surface) {
            select_texture(saved.surface,display);return;
        }
    throw std::invalid_argument("Saved surface texture has no native owner");
}
inline const Selection &selection() {
    if(!selected.surface || !selected.lease ||
       selected.epoch!=scene_source::world_epoch.load(std::memory_order_acquire))
        throw std::runtime_error("Native surface texture was not selected by its source");
    return selected;
}
// The capture slot is a selected offscreen color lease, never an EE image.
inline const Selection &capture_selection() {
    const auto &source=selection();
    if(!source.offscreen || source.offscreen->color.value!=source.surface)
        throw std::runtime_error("Captured texture has no explicit offscreen owner");
    return source;
}
inline bool texture_ready(unsigned index) {
    if(index==2 || index==3) {
        if(!at1_display_source::texture_descriptor(index))
            throw std::runtime_error("Display texture has no explicit native owner");
        return true;
    }
    if(index==4) {
        (void)capture_selection();
        return true;
    }
    return false;
}
inline void texture(screen_source::Draw &draw,std::uint64_t policy) {
    const auto &source=selection();
    draw.texture={};
    draw.texture.tex0=policy&scene_source::material_texture_fields;
    draw.texture.surface=source.surface;draw.surface_lease=source.lease;
}
inline void material(scene_source::WorldMaterial &material,std::uint64_t policy,unsigned context=0) {
    const auto &source=selection();
    if(context>=material.values.contexts.size())throw std::invalid_argument("Native surface texture context");
    auto &target=material.values.contexts[context];
    target.fields|=scene_source::WorldMaterialContext::texture;
    target.texture_mask=scene_source::material_texture_fields;
    target.texture_value=policy&target.texture_mask;target.replaces_image=true;
    material.surface_source=source.surface;material.surface_lease=source.lease;
}
} // namespace ps2::at1_surface_source
