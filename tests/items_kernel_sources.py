"""Production sources linked by the Items desktop coordinator/kernel fixtures."""
from pathlib import Path

_NATIVE = Path(__file__).resolve().parents[1] / "native"
ITEMS_KERNEL_SOURCES = tuple(_NATIVE / name for name in (
    "at1_pointer.cpp",
    "at1_pointer_runtime.cpp",
    "at1_crafting_pointer.cpp",
    "at1_dialogue_pointer.cpp",
    "at1_recipe_pointer.cpp",
    "at1_items_pointer.cpp",
    "at1_items_categories.cpp",
    "at1_items_confirmation.cpp",
    "at1_items_target.cpp",
    "at1_shop_pointer.cpp",
    "at1_battle_pointer.cpp",
    "at1_input_prompts.cpp",
    "at1_desktop_pointer.cpp",
    "at1_system_menu.cpp",
    "at1_widescreen.cpp",
))


def controlled_geometry(source: str, *, wide_geometry: str = "false") -> str:
    """Keep the existing extracted-AOT fixture's renderer boundary explicit.

    These fixtures execute the native draw/capture/selector bodies but stop at
    renderer endpoints. The controlled image uses only the real Coordinator's
    immutable Source, published by that draw, never a reconstructed action map.
    Actual packet emission, recording/rejection, clipping and retained native
    colors are covered by native_hud_source and the real Vulkan fixture.
    """
    source = source.replace("co.on_frame_submitted(",
                            "fixture_render::submitted<[] { return " + wide_geometry + "; }>(co,")
    source = source.replace("co.on_frame_presented(", "fixture_render::presented(co,")
    return r'''
#include "desktop_pointer.hpp"
#include "at1_desktop_pointer.hpp"
namespace fixture_render {
namespace pg=at1::presented_geometry;
inline bool renderer_geometry=true; // explicit missing/partial-image fault
struct Image {
    std::uint64_t frame{};
    desktop_input::GeometryReceipt geometry;
};
inline std::array<Image,4> images;
template<auto WideGeometry>
void submitted(ps2::at1_desktop_pointer::Coordinator &co,
               std::span<const std::uint8_t> ram,std::uint64_t frame,bool aspect=true) {
    const auto environment=desktop_input::pointer_bridge().environment();
    const bool recorded=renderer_geometry && (!environment.widescreen || WideGeometry());
    const float scale=environment.widescreen ? at1::camera::active_x_scale() : 1.f;
    // The original fixture deliberately stops at the template renderer. One
    // controlled invocation supplies its missing packet boundary, if needed.
    if(pg::active.identity.source==frame && !pg::parts)pg::issue();
    co.on_frame_submitted(ram,frame,aspect);
    auto &image=images[frame%images.size()];image={frame,{}};
    const auto source=pg::find(frame);
    if(!recorded || !source)return;
    pg::Roster roster;
    for(unsigned i=0;i<source->parts;++i)
        roster.accept(frame,source->ticket.identity.serial,source->ticket.packet_epoch,i);
    if(roster.complete(*source))image.geometry=pg::project(source,frame,scale);
}
bool presented(ps2::at1_desktop_pointer::Coordinator &co,std::uint64_t frame,
               bool success,bool aspect=true) {
    const auto &image=images[frame%images.size()];
    const auto geometry=image.frame==frame ? image.geometry : desktop_input::GeometryReceipt{};
    if(success)desktop_input::pointer_bridge().shown_scene(0,frame,false,geometry);
    return co.on_frame_presented(frame,success,aspect,0,{},geometry);
}
}
''' + source
