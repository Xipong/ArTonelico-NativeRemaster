"""Modern logical UI ownership, exact source frames and native present receipts."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[2]

def test_window_ui_cpu(tmp_path):
    binary=tmp_path/'window-ui'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
                    '-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all',
                    '-no-pie','-I'+str(ROOT/'native'),str(ROOT/'tests/ui/window_ui_cpu.cpp'),'-o',str(binary)],check=True,timeout=90)
    subprocess.run([str(binary)],check=True,timeout=30,
                   env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))

def test_window_ui_source_ownership():
    assert (ROOT/'native/at1_window_ui.hpp').is_file()
    assert not (ROOT/'upstream/runtime/runtime/include/at1_window_ui.hpp').exists()


def test_window_hud_incremental_uploads(tmp_path):
    from rendering.presentation.test_gpu_present_ack import scope

    gpu = ROOT / 'upstream/runtime/runtime/src/gs/gpu/gpu.cpp'
    source = gpu.read_text()
    (tmp_path / 'window_hud_upload_types.inc').write_text(scope(source, 'struct WindowLayer {') + ';\n')
    (tmp_path / 'window_hud_upload_functions.inc').write_text(scope(source, 'bool draw_window_ui(const at1::window_ui::Canvas &canvas,'))
    # Exercise the actual present-owner selection call, not a separate
    # test-only choice of which source frame consumes a staged HUD.
    present = scope(source, 'bool present(const DisplaySource &src, std::uint64_t source, int aspect_override,')
    seals = [line.strip() for line in present.splitlines() if line.strip().startswith('g_window_pictures.seal(')]
    assert len(seals) == 1
    (tmp_path / 'window_hud_present_seal.inc').write_text(seals[0] + '\n')
    binary = tmp_path / 'window-hud-upload'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20', '-O1', '-g',
                    '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'), '-I' + str(tmp_path),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/src'),
                    '-I' + str(ROOT / 'tests/vendor/wgpu-native/include'),
                    str(ROOT / 'tests/ui/window_hud_upload_cpu.cpp'), '-o', str(binary)],
                   check=True, timeout=90)
    subprocess.run([str(binary)], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
