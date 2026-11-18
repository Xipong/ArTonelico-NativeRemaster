"""PC settings output lease, production hit boxes and original dispatch."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_output_child_dispatch_and_pointer(tmp_path):
    program = tmp_path / 'pc-settings-page'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1',
        '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections',
        '-Wl,--gc-sections', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(ROOT / 'upstream/runtime/host'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        str(ROOT / 'tests/pc_settings_page_cpu.cpp'),
        str(ROOT / 'upstream/runtime/runtime/src/at1_input_prompts.cpp'), '-o', str(program),
    ], check=True, timeout=90)
    subprocess.run([str(program)], check=True, timeout=15)


def test_player_page_is_not_the_debug_entrypoint():
    source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
    assert 'PS2_PLAYER_MENU' not in source
    assert 'g_menu.open(false)' in source
    assert 'prepare_pc_page(g_pc_gpu_source,g_pc_gpu_aspect)' in source
    assert 'prepare_pc_page(g_sdl_picture.frame())' in source
