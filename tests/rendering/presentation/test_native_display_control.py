"""Production native picture selection, material inheritance and resource restore."""
import os
from pathlib import Path
import re
import sys

import pytest

from native_fixture_build import NativeProgram, ROOT, SANITIZERS, SECTIONS, WARNINGS, run_native, runtime_core


@pytest.fixture(scope='module')
def renderer(tmp_path_factory):
    tmp_path = tmp_path_factory.mktemp('native-display')
    runtime=ROOT/'upstream/runtime/runtime'
    private = []
    generated = os.environ.get('AT1_GENERATED')
    elf = os.environ.get('AT1_ELF')
    if generated and elf:
        sys.path.insert(0, str(ROOT/'tools'))
        from instrument_authored_effect_units import authenticate_elf, body, graph_unit
        authenticate_elf(Path(elf).read_bytes())
        name = 'unit_001E.cpp'
        source = graph_unit(name, (Path(generated)/name).read_text('ascii'))
        leaf = body(source, 0x17b454, 0x17b6cc)
        call = r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}'
        leaf, count = re.subn(call, r'surface_callee(c,\1);', leaf)
        assert count == 2
        (tmp_path/'hse_batch_plain.inc').write_text(leaf)
        private = [f'-I{tmp_path}', '-DAT1_RETAIL_EFFECT_LEAF', '-Wno-unused-label']

    return NativeProgram(
        (Path(__file__).with_name('native_display_control_cpu.cpp'),
         'tests/rendering/geometry/screen_source_draw_cpu.cpp', 'tests/native_battle_numbers_material_cpu.cpp',
         runtime/'src/render/renderer.cpp', *sorted((runtime/'src/render/source').glob('*.cpp')),
         runtime/'src/render/queue.cpp', runtime/'src/graphics_sync.cpp',
         runtime_core()/'runtime/src/os.cpp', 'native/at1_widescreen.cpp'),
        includes=(runtime/'include', runtime/'src', 'native', runtime.parent/'engine/include',
                  runtime.parent/'engine/vulkan/include'),
        flags=('-O0', '-g1', *WARNINGS, *SANITIZERS, *SECTIONS, '-pthread', *private),
        link=('-Wl,--gc-sections',), compiler='clang++', timeout=180,
    ).build(tmp_path/'native-display-control')


def check(renderer, case):
    run_native(renderer, case, environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})


@pytest.mark.parametrize("scenario", ["actors", "effects", "matrix-cameras", "model-resources", "model", "retained", "retained-edits", "retained-direct", "retained-camera", "room", "placement-inputs", "placement-runs", "ink", "inline", "atlas", "screen", "screen-aperture", "numbers", "queue", "blank", "images", "world-journal", "dialogue-journal", "masked", "fan", "capture", "capture-epochs", "capture-ram", "edges", "stalled-presentation"],
                         ids=["queued_actor_placements", "ordered_effect_receipts", "matrix_camera_residency", "model_parameter_residency", "model_batch_contract", "retained_batch_versions", "retained_parameter_edits", "retained_pending_direct_block", "retained_camera_versions", "room_range_versions", "shared_placement_inputs", "shared_open_placement_runs", "shared_ui_ink", "inline_fifo_burst", "inline_atlas_and_caption", "screen_draw_order", "ordered_aperture_observation", "battle_number_materials", "queued_ui", "blank_frame_retirement", "queued_image_revisions", "owned_world_journal", "owned_dialogue_edges", "masked_material_fold", "grouped_transition_fan", "ordered_capture_continuation", "retired_world_capture_bytes", "deferred_capture_ram", "full_fifo_source_clock", "stalled_production_source_admission"])
def test_source_draws(renderer, scenario):
    check(renderer, scenario)


@pytest.mark.parametrize("scenario", ["latest-scene", "exact-scene", "scene-residency",
                                      "scene-every-tick", "scene-half-rate", "writer-dependencies", "rectangle-parts-scene"])
def test_scene_demand(renderer, scenario):
    check(renderer, scenario)


def test_native_display_control_and_material_state(renderer):
    elf = Path(os.environ.get("AT1_ELF", ROOT / "game-data/boot.elf"))
    check(renderer, elf)


def test_retail_effect_batch(renderer):
    if not os.environ.get('AT1_GENERATED') or not os.environ.get('AT1_ELF'):
        pytest.skip('requires retail ELF and original AOT')
    check(renderer, 'retail-effect')
