"""Bounded native PC UI component gates; requires the workspace storage wrapper."""

from pathlib import Path

import json
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime'


def test_native_ui_geometry_and_target_admission():
    output = Path(os.environ['AGENT_OBJ_DIR']) / 'native-ui-cpu'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'native'),
               '-I' + str(RUNTIME / 'runtime/include'), '-I' + str(RUNTIME / 'runtime/src'),
               str(ROOT / 'tests/ui/native_ui_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    Path(os.environ['AGENT_OUT_DIR'], 'native-ui-cpu.json').write_text(json.dumps(result) + '\n')






def test_native_ui_pixel_stream_matches_dense_samples():
    output = Path(os.environ['AGENT_OBJ_DIR']) / 'native-ui-stream'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'native'),
               str(ROOT / 'tests/ui/native_ui_stream_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    Path(os.environ['AGENT_OUT_DIR'], 'native-ui-stream.json').write_text(json.dumps(result) + '\n')


def test_native_pc_page_dense_glyph_producer():
    """Actual PC-page C++ producer with admitted RAM, outlines and sink."""
    output = Path(os.environ['AGENT_OBJ_DIR']) / 'native-pc-density'
    font = ROOT / 'localization/ru-opening/typeface/DaysOne-Regular.ttf'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections',
               '-Wl,--gc-sections', '-pthread', '-I' + str(ROOT / 'native'), '-I' + str(RUNTIME / 'host'),
               '-I' + str(RUNTIME / 'runtime/include'), '-I' + str(RUNTIME / 'runtime/src'),
               str(ROOT / 'tests/ui/native_pc_density_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output), str(font), str(ROOT / 'localization/pc-settings.lang')],
                         text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    assert result['density'] == 2 and result['logical_width'] == 432 and result['logical_height'] == 342
    assert result['real_pc_pages'] == 160
    Path(os.environ['AGENT_OUT_DIR'], 'native-pc-density.json').write_text(json.dumps(result) + '\n')


def test_native_ui_glyph_atlas_matches_cpu_painter():
    output = Path(os.environ['AGENT_OBJ_DIR']) / 'native-ui-atlas'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'native'),
               str(ROOT / 'tests/ui/native_ui_atlas_cpu.cpp'), '-o', str(output)]
    if os.environ.get('AT1_UI_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    build = subprocess.run(command, text=True, capture_output=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    run = subprocess.run([str(output)], text=True, capture_output=True, timeout=30)
    assert run.returncode == 0, run.stdout + run.stderr
    result = json.loads(run.stdout)
    Path(os.environ['AGENT_OUT_DIR'], 'native-ui-atlas.json').write_text(json.dumps(result) + '\n')
