#!/usr/bin/env python3
"""Final native screen stage: source values replace all retired draw transport."""
from __future__ import annotations
import re
from pathlib import Path

from instrument_graphics_boot_units import instrument_unit as boot
from instrument_animated_strip_units import instrument_unit as animated_strip
from instrument_graphics_sdk_units import instrument_unit as sdk
from instrument_texture_construction_units import instrument_unit as construction
from instrument_texture_lifecycle_units import instrument_unit as texture_lifecycle
from instrument_projected_units import instrument_unit as projected
from instrument_capture_surface_units import instrument_unit as capture
from instrument_screen_ui_units import instrument_unit as ui
from instrument_screen_ui_leaf_units import instrument_unit as ui_leaf
from instrument_screen_primitive_units import instrument_unit as primitive
from instrument_hse_transform import instrument_unit as hse_transform
from instrument_hse_pose import instrument_unit as hse_pose
from instrument_screen_backdrop_units import instrument_unit as backdrop
from instrument_screen_record_units import instrument_unit as screen_record
from instrument_screen_ribbon_units import instrument_unit as ribbon
from instrument_screen_callback_units import instrument_unit as callback_screen
from instrument_geometry_record_units import instrument_unit as geometry_record
from instrument_effect_mesh_units import instrument_unit as effect_mesh
from instrument_retired_graphics_units import instrument_unit as retired_graphics
from instrument_vram_retirement_units import instrument_unit as vram_retirement
from instrument_texture_residency_units import instrument_unit as residency
from instrument_graphics_sdk_units import RETIRED as SDK_RANGES
from instrument_vram_retirement_units import RETIRED as VRAM_RANGES
from instrument_texture_lifecycle_units import RETIRED as PLACEMENT_RANGES
from instrument_texture_residency_units import FIRST as EVICTION_FIRST, LAST as EVICTION_LAST
from instrument_retired_graphics_units import FONT_RANGES, MATERIAL_RANGES
from aot_stage import ELF_SHA256, plain_path, require_retail_elf, sha

AUTHORS = (boot, texture_lifecycle, construction, capture, screen_record,
           ribbon, callback_screen, geometry_record, animated_strip, projected, primitive,
           ui, ui_leaf, backdrop, effect_mesh, retired_graphics, residency, sdk,
           vram_retirement)
MODULES=(
 'tools/aot_stage.py','tools/game_source_bindings.py',
 'tools/instrument_vram_retirement_units.py','upstream/runtime/runtime/include/at1_resource_lifecycle_source.hpp',
 'tools/instrument_texture_residency_units.py','upstream/runtime/runtime/include/at1_texture_manager.hpp',
 'upstream/runtime/runtime/include/at1_tim2_transfer.hpp',
 'upstream/runtime/runtime/include/at1_frame_finish_source.hpp',
 'upstream/runtime/runtime/include/at1_game_cadence.hpp',
 'tools/instrument_animated_strip_units.py','upstream/runtime/runtime/include/at1_animated_strip_source.hpp',
 'tools/instrument_geometry_record_units.py','upstream/runtime/runtime/include/at1_geometry_record_source.hpp',
 'tools/instrument_screen_callback_units.py','upstream/runtime/runtime/include/at1_callback_screen_source.hpp',
 'tools/instrument_screen_ribbon_units.py','upstream/runtime/runtime/include/at1_ribbon_source.hpp',
 'tools/instrument_graphics_sdk_units.py','upstream/runtime/runtime/include/at1_graphics_sdk_source.hpp',
 'tools/instrument_effect_mesh_units.py','upstream/runtime/runtime/include/at1_mesh_source.hpp',
 'upstream/runtime/runtime/include/at1_effect_depth.hpp',
 'tools/instrument_retired_graphics_units.py',
 'tools/instrument_capture_surface_units.py','upstream/runtime/runtime/include/at1_capture_source.hpp',
 'tools/instrument_screen_backdrop_units.py','upstream/runtime/runtime/include/at1_backdrop_source.hpp',
 'tools/instrument_graphics_boot_units.py','upstream/runtime/runtime/include/at1_graphics_boot_source.hpp',
 'tools/instrument_texture_construction_units.py','upstream/runtime/runtime/include/at1_texture_construction_source.hpp',
 'tools/instrument_texture_lifecycle_units.py',
 'tools/instrument_projected_units.py','upstream/runtime/runtime/include/at1_projected_source.hpp',
 'tools/instrument_screen_record_units.py','upstream/runtime/runtime/include/at1_screen_record_source.hpp',
 'tools/instrument_screen_ui_leaf_units.py','upstream/runtime/runtime/include/at1_ui_leaf_source.hpp',
 'upstream/runtime/runtime/include/at1_surface_geometry_source.hpp',
 'upstream/runtime/runtime/include/at1_effect_surface_source.hpp','upstream/runtime/runtime/include/at1_surface_source.hpp',
 'upstream/runtime/runtime/include/at1_effect_graph_state.hpp',
 'native/at1_surface_resources.hpp',
 'tools/instrument_screen_primitive_units.py','upstream/runtime/runtime/include/at1_primitive_source.hpp',
 'tools/instrument_hse_transform.py','native/at1_actor_projection.hpp',
 'tools/instrument_hse_pose.py','native/at1_hse_timeline.hpp',
 'upstream/runtime/engine/include/at1/hse_source.hpp','upstream/runtime/engine/include/at1/effect_hse_projected.hpp',
 'upstream/runtime/engine/include/at1/effect_trig.hpp',
 'upstream/runtime/runtime/include/at1_model_transform.hpp',
 'native/at1_battle_pointer.hpp',
 'tools/instrument_screen_ui_units.py',
 'upstream/runtime/runtime/include/at1_screen_source.hpp','upstream/runtime/runtime/include/at1_ui_screen.hpp',
 'upstream/runtime/runtime/include/at1_ui_texture_source.hpp','upstream/runtime/runtime/include/at1_font_source.hpp',
 'upstream/runtime/runtime/include/at1_screen_material_source.hpp',
 'upstream/runtime/runtime/include/at1_battle_hud.hpp','native/at1_widescreen.hpp','native/at1_widescreen.cpp',
 'native/at1_text_overlay.hpp','native/at1_text_overlay.cpp','native/at1_dialogue_anchor_intent.hpp',
 'native/at1_system_menu.hpp','native/at1_system_menu.cpp','native/at1_texture_labels.hpp','native/at1_texture_labels.cpp',
 'native/at1_caption_outline.hpp','native/stb_truetype.h','native/at1_sha256.hpp',
 'native/at1_map_captions.hpp','native/at1_caption_image.hpp','native/at1_result_captions.hpp','native/at1_enemy_name_captions.hpp',
)

def module_sources(project):
    return {name:sha(plain_path(project/name).read_bytes()) for name in MODULES}

def validate_retired_calls(files):
    """Resolve cross-unit dispatch slots and scheduler PCs against retired source ranges."""
    families = (
        ('SDK font', FONT_RANGES), ('SDK material', MATERIAL_RANGES),
        ('SDK entry', SDK_RANGES), ('VRAM owner', VRAM_RANGES),
        ('texture placement', PLACEMENT_RANGES),
        ('texture eviction', ((EVICTION_FIRST, EVICTION_LAST),)),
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


def transform(stage, elf):
    data = require_retail_elf(plain_path(elf).read_bytes())
    files = stage.inputs
    from aot_stage import previous_stage
    previous_stage('texture_label')
    results=dict(files)
    for name,value in files.items():
        if not name.startswith('unit_') or not name.endswith('.cpp'):continue
        original=value.decode('ascii')
        source=original
        for author in AUTHORS:
            source = author(name, source, data)
        source=hse_transform(name,source)
        source=hse_pose(name,source)
        if source is not original:
            results[name]=source.encode('ascii')
    validate_retired_calls(results)
    project=Path(__file__).resolve().parents[1]
    record={'format':'at1-screen-unit-output-v1',
            'input':{'elf_sha256':ELF_SHA256},
            'instrumenter_sha256':sha(Path(__file__).read_bytes()),
            'module_sources':module_sources(project)}
    return stage.publish(results, record)
