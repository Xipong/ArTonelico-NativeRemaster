#!/usr/bin/env python3
"""Final native screen stage: source values replace all retired draw transport."""
from __future__ import annotations
import argparse
import json
import re
from pathlib import Path

from instrument_fastboot_units import ELF_SHA256,ELF_SIZE,plain_path,read_inputs,sha
from instrument_graphics_boot_units import instrument_unit as boot
from instrument_frame_finish_units import instrument_unit as frame_finish
from instrument_animated_strip_units import instrument_unit as animated_strip
from instrument_graphics_sdk_units import instrument_unit as sdk
from instrument_texture_construction_units import instrument_unit as construction
from instrument_texture_lifecycle_units import instrument_unit as texture_lifecycle
from instrument_projected_units import instrument_unit as projected
from instrument_capture_surface_units import instrument_unit as capture
from instrument_screen_ui_units import instrument_unit as ui
from instrument_screen_ui_leaf_units import instrument_unit as ui_leaf
from instrument_screen_font_units import instrument_unit as font
from instrument_screen_primitive_units import instrument_unit as primitive
from instrument_hse_transform import instrument_unit as hse_transform
from instrument_hse_pose import instrument_unit as hse_pose
from instrument_screen_surface_geometry_units import instrument_unit as surface_geometry
from instrument_screen_backdrop_units import instrument_unit as backdrop
from instrument_screen_material_units import instrument_unit as material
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
from aot_stage import publish

RECEIPT='at1-screen-instrumentation.json'
PREDECESSOR='at1-texture-label-instrumentation.json'
MODULES=(
 'tools/aot_stage.py',
 'tools/instrument_vram_retirement_units.py','upstream/runtime/runtime/include/at1_resource_lifecycle_source.hpp',
 'tools/instrument_texture_residency_units.py','upstream/runtime/runtime/include/at1_texture_manager.hpp',
 'upstream/runtime/runtime/include/at1_tim2_transfer.hpp',
 'tools/instrument_frame_finish_units.py','upstream/runtime/runtime/include/at1_frame_finish_source.hpp',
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
 'tools/instrument_texture_lifecycle_units.py','upstream/runtime/runtime/include/at1_texture_manager.hpp',
 'upstream/runtime/runtime/include/at1_tim2_transfer.hpp',
 'tools/instrument_projected_units.py','upstream/runtime/runtime/include/at1_projected_source.hpp',
 'tools/instrument_screen_record_units.py','upstream/runtime/runtime/include/at1_screen_record_source.hpp',
 'tools/instrument_screen_ui_leaf_units.py','upstream/runtime/runtime/include/at1_ui_leaf_source.hpp',
 'tools/instrument_screen_surface_geometry_units.py','upstream/runtime/runtime/include/at1_surface_geometry_source.hpp',
 'upstream/runtime/runtime/include/at1_effect_surface_source.hpp','upstream/runtime/runtime/include/at1_surface_source.hpp',
 'upstream/runtime/runtime/include/at1_effect_graph_state.hpp',
 'native/at1_surface_resources.hpp',
 'tools/instrument_screen_primitive_units.py','upstream/runtime/runtime/include/at1_primitive_source.hpp',
 'tools/instrument_hse_transform.py','native/at1_actor_projection.hpp',
 'tools/instrument_hse_pose.py','native/at1_hse_timeline.hpp',
 'upstream/runtime/engine/include/at1/hse_source.hpp','upstream/runtime/engine/include/at1/effect_hse_projected.hpp',
 'upstream/runtime/engine/include/at1/effect_trig.hpp',
 'upstream/runtime/runtime/include/at1_model_transform.hpp',
 'native/at1_art_trace.hpp','native/at1_battle_pointer.hpp',
 'tools/instrument_screen_ui_units.py','tools/instrument_screen_font_units.py','tools/instrument_screen_material_units.py',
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
    units = {name: data.decode('ascii') if isinstance(data, bytes) else data
             for name, data in files.items() if re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', name)}
    slots = {(name[:-4], slot): int(pc, 16) for name, text in units.items()
             for slot, pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});', text)}
    for name, text in units.items():
        # Source witnesses quote pre-transform calls that no longer execute.
        code = re.sub(r'^// AT1_SOURCE[^\n]*\n', '', text, flags=re.M)
        targets = {slots.get(call) for call in re.findall(r'\b(unit_[0-9A-F]{4})\(c,\s*(\d+)u', code)}
        targets.update(int(pc, 16) for pc in re.findall(r'\bc\.pc\s*=\s*0x([0-9a-fA-F]+)', code))
        for pc in targets - {None}:
            if (family := retired.get(pc & ~3)) is not None:
                raise ValueError(f'retired {family} still has a source caller: {name}:{pc:#x}')


def instrument(folder,output,elf):
    folder,output,elf=plain_path(folder),plain_path(output),plain_path(elf)
    if output.exists() or output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('native screen stage requires fresh disjoint output')
    data=elf.read_bytes()
    if len(data)!=ELF_SIZE or sha(data)!=ELF_SHA256:
        raise ValueError('native screen stage requires the authenticated retail ELF')
    files=read_inputs(folder)
    if RECEIPT in files or PREDECESSOR not in files:raise ValueError('native screen predecessor missing or stage already applied')
    before={name:sha(value) for name,value in files.items()}
    predecessor=json.loads(files[PREDECESSOR])
    if predecessor.get('format')!='at1-texture-label-unit-output-v3' or predecessor.get('input',{}).get('elf_sha256')!=ELF_SHA256 or \
       {**predecessor.get('files',{}),PREDECESSOR:sha(files[PREDECESSOR])}!=before:
        raise ValueError('native screen complete predecessor binding drift')
    results=dict(files)
    for name,value in files.items():
        if not name.startswith('unit_') or not name.endswith('.cpp'):continue
        source=value.decode('ascii')
        source=boot(name,source,data)
        source=frame_finish(name,source,data)
        source=texture_lifecycle(name,source,data)
        source=construction(name,source,data)
        source=capture(name,source,data)
        source=material(name,source,data)
        source=screen_record(name,source,data)
        source=ribbon(name,source,data)
        source=callback_screen(name,source,data)
        source=geometry_record(name,source,data)
        source=animated_strip(name,source,data)
        source=projected(name,source,data)
        source=font(name,source,data)
        source=primitive(name,source,data)
        source=surface_geometry(name,source,data)
        source=ui(name,source,data)
        source=ui_leaf(name,source,data)
        source=backdrop(name,source,data)
        source=effect_mesh(name,source,data)
        source=retired_graphics(name,source,data)
        source=residency(name,source,data)
        source=sdk(name,source,data)
        source=vram_retirement(name,source,data)
        source=hse_transform(name,source)
        source=hse_pose(name,source)
        results[name]=source.encode('ascii')
    validate_retired_calls(results)
    project=Path(__file__).resolve().parents[1]
    record={'format':'at1-screen-unit-output-v1',
            'input':{'elf_sha256':ELF_SHA256,'files':before},
            'instrumenter_sha256':sha(Path(__file__).read_bytes()),
            'module_sources':module_sources(project),
            'files':{name:sha(value) for name,value in results.items()}}
    if files!=read_inputs(folder):raise ValueError('native screen input changed during translation')
    return publish(output, results, RECEIPT, record)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ('input','output','elf'):parser.add_argument('--'+name,required=True,type=Path)
    args=parser.parse_args();record=instrument(args.input,args.output,args.elf)
    print('Native screen authors:',len(record['files']))

if __name__=='__main__':main()
