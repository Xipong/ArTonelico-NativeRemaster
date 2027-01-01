#!/usr/bin/env python3
"""Final native screen stage: source values replace all retired draw transport."""
from __future__ import annotations
import re
from pathlib import Path

import instrument_animated_strip_units as animated_strip
import instrument_effect_camera_units as effect_camera
import instrument_effect_mesh_units as effect_mesh
import instrument_geometry_record_units as geometry_record
import instrument_hse_pose as hse_pose
import instrument_hse_transform as hse_transform
import instrument_projected_units as projected
import instrument_screen_backdrop_units as backdrop
import instrument_screen_primitive_units as primitive
import instrument_screen_ribbon_units as ribbon
import instrument_screen_ui_leaf_units as ui_leaf
import instrument_screen_ui_units as ui
from native_screen_plan import SDK_RANGES, VRAM_RANGES, FONT_RANGES, MATERIAL_RANGES, PLACEMENT_RANGES, TEXTURE_EVICTION_RANGE
from aot_stage import ELF_SHA256, plain_path, require_retail_elf, sha

# Keep the dependency order for authors sharing a unit. Untouched units
# never enter the text transform; the retired-call proof still reads them.
AUTHORS = {}
for module, units in ((ribbon, ribbon.UNITS), (geometry_record, geometry_record.SPANS),
                      (animated_strip, animated_strip.UNITS), (projected, projected.UNITS),
                      (primitive, primitive.UNITS), (ui, ui.SPANS), (ui_leaf, ui_leaf.UNITS),
                      (backdrop, backdrop.SPANS), (effect_mesh, effect_mesh.SPANS),
                      (hse_transform, hse_transform.UNITS),
                      (hse_pose, hse_pose.UNITS)):
    for unit in units:
        AUTHORS.setdefault(unit, []).append(module.instrument_unit)

MODULES=(
 'tools/aot_stage.py','tools/game_source_bindings.py',
 'upstream/runtime/runtime/include/at1_resource_lifecycle_source.hpp',
 'upstream/runtime/runtime/include/at1_texture_manager.hpp',
 'upstream/runtime/runtime/include/at1_image_source.hpp',
 'upstream/runtime/core/runtime/include/ps2/image_source.hpp',
 'upstream/runtime/runtime/include/at1_tim2_transfer.hpp',
 'upstream/runtime/runtime/include/at1_frame_finish_source.hpp',
 'upstream/runtime/runtime/include/at1_game_cadence.hpp',
 'upstream/runtime/runtime/include/at1_world_map_timing.hpp',
 'tools/instrument_animated_strip_units.py','upstream/runtime/runtime/include/at1_animated_strip_source.hpp',
 'tools/instrument_geometry_record_units.py','upstream/runtime/runtime/include/at1_geometry_record_source.hpp',
 'upstream/runtime/runtime/include/at1_callback_screen_source.hpp',
 'tools/instrument_screen_ribbon_units.py','upstream/runtime/runtime/include/at1_ribbon_source.hpp',
 'upstream/runtime/runtime/include/at1_graphics_sdk_source.hpp',
 'tools/instrument_effect_mesh_units.py','upstream/runtime/runtime/include/at1_mesh_source.hpp',
 'upstream/runtime/runtime/include/at1_effect_depth.hpp',
 'upstream/runtime/runtime/include/at1_capture_source.hpp',
 'tools/instrument_screen_backdrop_units.py','upstream/runtime/runtime/include/at1_backdrop_source.hpp',
 'upstream/runtime/runtime/include/at1_graphics_boot_source.hpp',
 'upstream/runtime/runtime/include/at1_texture_construction_source.hpp',
 'tools/instrument_projected_units.py','upstream/runtime/runtime/include/at1_projected_source.hpp',
 'tools/instrument_effect_camera_units.py','upstream/runtime/runtime/include/at1_projected_strip.hpp',
 'upstream/runtime/runtime/include/at1_effect_camera.hpp','upstream/runtime/core/runtime/include/ps2/vu_matrix.hpp',
 'upstream/runtime/runtime/include/at1_strip_math.hpp',
 'upstream/runtime/runtime/include/at1_effect_geometry.hpp','upstream/runtime/runtime/include/at1_field_camera.hpp',
 'upstream/runtime/runtime/include/at1_world_memory.hpp',
 'upstream/runtime/runtime/include/at1_scene_source.hpp','upstream/runtime/runtime/include/at1_visual_state.hpp',
 'upstream/runtime/runtime/include/at1_screen_record_source.hpp',
 'tools/instrument_screen_ui_leaf_units.py','upstream/runtime/runtime/include/at1_ui_leaf_source.hpp',
 'upstream/runtime/runtime/include/at1_surface_geometry_source.hpp',
 'upstream/runtime/runtime/include/at1_effect_surface_source.hpp','upstream/runtime/runtime/include/at1_surface_source.hpp',
 'upstream/runtime/runtime/include/at1_effect_graph_cut.hpp',
 'upstream/runtime/core/runtime/include/at1_surface_resources.hpp',
 'upstream/runtime/core/runtime/include/ps2/gs_image_transfer.hpp',
 'upstream/runtime/core/runtime/include/ps2/texture_atlas.hpp',
 'tools/instrument_screen_primitive_units.py','upstream/runtime/runtime/include/at1_primitive_source.hpp',
 'tools/instrument_hse_transform.py','native/at1_actor_projection.hpp',
 'tools/instrument_hse_pose.py','native/at1_hse_timeline.hpp',
 'upstream/runtime/core/engine/include/at1/hse_source.hpp','upstream/runtime/engine/include/at1/effect_hse_projected.hpp',
 'upstream/runtime/engine/include/at1/effect_trig.hpp',
 'upstream/runtime/runtime/include/at1_scene_camera.hpp',
 'upstream/runtime/runtime/include/at1_model_transform.hpp',
 'native/at1_battle_pointer.hpp',
 'tools/instrument_screen_ui_units.py',
 'upstream/runtime/runtime/include/at1_screen_source.hpp','upstream/runtime/runtime/include/at1_ui_screen.hpp',
 'upstream/runtime/runtime/include/at1_ui_texture_source.hpp','upstream/runtime/runtime/include/at1_font_source.hpp',
 'upstream/runtime/runtime/include/at1_screen_material_source.hpp',
 'upstream/runtime/runtime/include/at1_battle_hud.hpp','native/at1_widescreen.hpp','native/at1_widescreen.cpp',
 'native/at1_text_overlay.hpp','native/at1_text_overlay.cpp','native/at1_dialogue_anchor_intent.hpp',
 'native/at1_system_menu.hpp','native/at1_system_menu.cpp','native/at1_texture_labels.hpp','native/at1_texture_labels.cpp',
 'native/at1_caption_outline.hpp','native/stb_truetype.h','upstream/runtime/core/runtime/include/at1_sha256.hpp',
 'upstream/runtime/core/runtime/include/ps2/font_raster.hpp',
 'native/at1_item_sheet.hpp','native/at1_map_captions.hpp','native/at1_caption_image.hpp','native/at1_result_captions.hpp','native/at1_enemy_name_captions.hpp',
)

def validate_retired_calls(files):
    """Resolve cross-unit dispatch slots and scheduler PCs against retired source ranges."""
    families = (
        ('SDK font', FONT_RANGES), ('SDK material', MATERIAL_RANGES),
        ('SDK entry', SDK_RANGES), ('VRAM owner', VRAM_RANGES),
        ('texture placement', PLACEMENT_RANGES),
        ('texture eviction', (TEXTURE_EVICTION_RANGE,)),
    )
    retired = {}
    for family, ranges in families:
        for first, last in ranges:
            for pc in range(first, last, 4):
                retired.setdefault(pc, family)
    # Scan the admitted ASCII directly. Only units that own a retired PC can
    # contribute a dispatch slot; callers and scheduler PCs can occur anywhere.
    owners = {f'unit_{(pc - 0x100000) >> 14:04X}.cpp' for pc in retired}
    units = {name: data.encode('ascii') if isinstance(data, str) else data
             for name, data in files.items() if re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', name)}
    slots = {(name[:-4].encode(), slot): pc for name in owners & units.keys()
             for slot, label in re.findall(rb'case (\d+)u: goto L_([0-9A-F]{8});', units[name])
             if (pc := int(label, 16)) in retired}
    for name, code in units.items():
        if b'// AT1_SOURCE' in code:
            code = re.sub(rb'^// AT1_SOURCE[^\n]*\n', b'', code, flags=re.M)
        targets = {slots.get(call) for call in re.findall(rb'(unit_[0-9A-F]{4})\(c,\s*(\d+)u', code)}
        targets.update(int(pc, 16) for pc in re.findall(rb'c\.pc\s*=\s*0x([0-9a-fA-F]+)', code))
        for pc in targets - {None}:
            if (family := retired.get(pc & ~3)) is not None:
                raise ValueError(f'retired {family} still has a source caller: {name}:{pc:#x}')


def transform(files, elf):
    data = require_retail_elf(plain_path(elf).read_bytes())
    results=dict(files)
    for name, value in files.items():
        authors=AUTHORS.get(name,())
        if not authors and b'c.vu0' not in value and b'vcallms(c,' not in value and b'at1_field_camera.hpp' not in value and b'at1_qmap_atlas.hpp' not in value:
            continue
        original = source = value.decode('ascii')
        for author in authors:
            source = author(name, source, data)
        source=effect_camera.instrument_unit(name,source,data)
        if source is not original:
            results[name]=source.encode('ascii')
    validate_retired_calls(results)
    record={'format':'at1-screen-unit-output-v1',
            'input':{'elf_sha256':ELF_SHA256},
            'instrumenter_sha256':sha(Path(__file__).read_bytes())}
    return results, record
