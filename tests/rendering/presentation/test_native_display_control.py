"""Production native picture selection, material inheritance and resource restore."""
import os
from pathlib import Path
import shlex
import subprocess

import pytest

ROOT=Path(__file__).resolve().parents[3]


@pytest.fixture(scope='module')
def renderer(tmp_path_factory):
    tmp_path = tmp_path_factory.mktemp('native-display')
    runtime=ROOT/'upstream/runtime/runtime'
    binary=tmp_path/'native-display-control'
    subprocess.run([*shlex.split(os.environ.get('CXX','clang++')),'-std=c++20','-O0','-g1',
        '-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-pthread',
        '-I'+str(runtime/'include'),'-I'+str(runtime/'src'),'-I'+str(ROOT/'native'),
        '-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(ROOT/'upstream/runtime/engine/vulkan/include'),
        Path(__file__).with_name('native_display_control_cpu.cpp'),
        ROOT/'tests/rendering/geometry/screen_source_draw_cpu.cpp',
        ROOT/'tests/native_battle_numbers_material_cpu.cpp',
        runtime/'src/render/renderer.cpp',runtime/'src/render/queue.cpp',runtime/'src/graphics_sync.cpp',
        ROOT/'native/at1_widescreen.cpp','-o',binary],check=True,timeout=180)
    return binary


@pytest.mark.parametrize("scenario", ["effects", "matrix-cameras", "model-resources", "model", "retained", "retained-edits", "retained-direct", "retained-camera", "room", "placement-inputs", "placement-runs", "ink", "inline", "atlas", "screen", "numbers", "queue", "blank", "images", "world-journal", "dialogue-journal", "masked", "fan", "capture", "capture-ram", "edges"],
                         ids=["ordered_effect_receipts", "matrix_camera_residency", "model_parameter_residency", "model_batch_contract", "retained_batch_versions", "retained_parameter_edits", "retained_pending_direct_block", "retained_camera_versions", "room_range_versions", "shared_placement_inputs", "shared_open_placement_runs", "shared_ui_ink", "inline_fifo_burst", "inline_atlas_and_caption", "screen_draw_order", "battle_number_materials", "queued_ui", "blank_frame_retirement", "queued_image_revisions", "owned_world_journal", "owned_dialogue_edges", "masked_material_fold", "grouped_transition_fan", "ordered_capture_continuation", "deferred_capture_ram", "full_fifo_source_clock"])
def test_source_draws(renderer, scenario):
    subprocess.run([renderer, scenario], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0:halt_on_error=1"))


def test_native_display_control_and_material_state(renderer):
    elf = Path(os.environ.get("AT1_ELF", ROOT / "game-data/boot.elf"))
    subprocess.run([renderer, elf],check=True,timeout=30,
        env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
