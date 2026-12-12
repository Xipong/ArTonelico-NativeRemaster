#pragma once
#include "at1_display_source.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_hud_source.hpp"
#include "at1_texture_manager.hpp"
#include "at1_window_ui.hpp"
#include "ps2/cpu.hpp"
#include "at1_source_witness.hpp"

namespace ps2::at1_ui_texture_source {
enum class Writer : unsigned { sprite, stretched, mirrored, tiled, burst, quad, record_sprite };
using source_witness::Proof;
inline constexpr Proof sources[]{
    Proof::ui_texture,Proof::ui_stretched_texture,Proof::ui_mirrored_texture,
    Proof::ui_tiled_texture,Proof::ui_burst_texture,Proof::ui_quad_texture,
    Proof::ui_record_texture,
};
inline bool source_matches(Writer writer=Writer::sprite) noexcept {
    const auto index=unsigned(writer);
    return index<std::size(sources) && source_witness::matches(sources[index]);
}
inline ::at1::hud_source::TextureSource capture(std::uint32_t index,std::uint64_t tex0,Writer writer=Writer::sprite) noexcept {
    constexpr auto first=at1_texture_manager::descriptors, stride=at1_texture_manager::stride;
    if (index>(kRamSize-first-stride)/stride || !source_matches(writer)) return {};
    const auto descriptor=first+stride*index;
    if (ld64(descriptor+32)!=tex0) return {};
    if (index==2 || index==3)
        return {tex0,{}, {},at1_display_source::texture_descriptor(index).value};
    return {tex0,at1_texture_manager::image_source(descriptor),at1_texture_manager::palette_source(descriptor,tex0)};
}
inline bool prepare_record_sprite(Cpu &c) {
    if(c.r[31].w[0]!=0x14d554)return false;
    if(!source_matches(Writer::record_sprite))
        throw std::runtime_error("Native movie record writer changed");
    return renderer::at1_fmv::prepare_record_sprite(c);
}
} // namespace ps2::at1_ui_texture_source
