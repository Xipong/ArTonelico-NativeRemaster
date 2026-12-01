#pragma once

#include "at1_encounter_gauge.hpp"
#include "at1_encounter_hud_assets.hpp"
#include "ps2/memory.hpp"
#include <atomic>
#include <memory>

namespace ps2::at1_encounter_hud {
namespace hud = ::at1::authored_hud;
namespace win = ::at1::window_ui;
using Atlas = ::at1::encounter_hud_assets::Atlas;

// Disc lifetime only; no renderer or EE resource address is an atlas key.
#if defined(__cpp_lib_atomic_shared_ptr) && __cpp_lib_atomic_shared_ptr >= 201711L
inline std::atomic<std::shared_ptr<const Atlas>> installed{};
#else
inline std::shared_ptr<const Atlas> installed;
#endif
inline void bind_installed(Atlas atlas = {}) noexcept {
    std::shared_ptr<const Atlas> next;
    try { if(atlas.image()) next=std::make_shared<const Atlas>(std::move(atlas)); }
    catch(const std::bad_alloc &) {}
    std::atomic_store(&installed,std::move(next));
}
inline auto mounted_atlas() noexcept { return std::atomic_load(&installed); }

// Atlas cells are private to the following source records. The backing and
// fill intentionally share a cell; the frame starts on the next row. Crops
// retain exact authored point phase at that touching seam (no bilinear halo).
inline constexpr std::array<hud::Slot,3> slots{{
    {0x415c4c, {0,0,130,14}},
    {at1_encounter_gauge::kFillSprite, {0,0,130,14}},
    {0x415c38, {52,14,256,128}},
}};

// Single value-owned layer in original backing/fill/frame order. This entry
// accepts only the authenticated field layer and its original modulation;
// material, geometry and atlas come from the author, not renderer state.
inline bool canvas(const at1_encounter_gauge::PreparedDraw &draw, hud::State state, const Atlas &atlas,
                   const ::at1::ui_coordinates::CanvasSpace &space, std::uint64_t frame, std::uint64_t epoch,
                   win::Canvas &out) noexcept {
    if (!atlas.image() || (draw.count!=2 && draw.count!=3)) return false;
    const auto row=[&](unsigned i, unsigned slot) {
        return hud::Type0{draw.sprites[i].descriptor,draw.sprites[i].sprite,slots[slot],atlas.image()};
    };
    const std::array rows{row(0,0),row(1,draw.count==2 ? 2 : 1),row(2,2)};
    return hud::canvas(std::span(rows).first(draw.count),draw.x,draw.y,state,space,frame,epoch,out,
                       ::at1::ui_layout::field_encounter);
}

// Call only at the authenticated 1CAE50 seam, after prepare_fill and before
// the JAL/delay slot. The presentation owner supplies the actual source ticket.
// This is only a candidate. The producer accounts for the original texture,
// queue, and vertex-state side effects before it can retire the old raster.
inline bool prepare(const at1_encounter_gauge::PreparedDraw &draw,const Atlas &atlas,
                    const ::at1::ui_coordinates::CanvasSpace &space,
                    std::uint64_t frame,std::uint64_t epoch,win::Canvas &out) noexcept {
    if(g_watch_on || ld32(0xa7a798u))return false;
    const auto alpha=std::bit_cast<std::int32_t>(ld32(0xc265dcu));
    if(alpha<0 || alpha>128)return false;
    return canvas(draw,{ld32(0xa7a778u),alpha},atlas,space,frame,epoch,out);
}
inline bool capture_before_call(const Cpu &c, const Atlas &atlas, const ::at1::ui_coordinates::CanvasSpace &space,
                                std::uint64_t frame, std::uint64_t epoch, win::Canvas &out) noexcept {
    at1_encounter_gauge::PreparedDraw draw;
    if (!at1_encounter_gauge::capture_prepared_draw_before_call(c,draw)) return false;
    return prepare(draw,atlas,space,frame,epoch,out);
}

inline bool stage_before_call(const Cpu &c, const Atlas &atlas, const ::at1::ui_coordinates::CanvasSpace &space,
                              std::uint64_t frame, std::uint64_t epoch) {
    if (!win::available() || win::display()!=space.display) return false;
    win::Canvas group;
    return capture_before_call(c,atlas,space,frame,epoch,group) && win::submit(std::move(group));
}
} // namespace ps2::at1_encounter_hud
