#!/usr/bin/env python3
"""Replay field-marker packets on the sole native renderer, using Linux Vulkan.

The inputs are captured registers and geometry with a synthetic atlas/CLUT.
Each layer is also drawn unblended to expose its shaded RGBA. The independent
oracle applies the signed source-over blend to those bytes in submission order.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

import numpy as np

from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'
GPU = RUNTIME / 'src/gs/gpu'
CASES = [(640, 448, False, False, 143), (2560, 1440, True, False, 143),
         (1365, 767, True, True, 143), (1365, 767, True, True, 128)]
BG = [30, 76, 159, 0]


def build(folder, sdk):
    folder.mkdir()
    hw, source_memory = ((GPU / name).read_text() for name in ('hwdraw.wgsl', 'source_memory.wgsl'))
    gpu, gs = (GPU / 'gpu.cpp').read_text(), (GPU.parent / 'gs.cpp').read_text()
    # Real packet setup and address tables without the EE scheduler or window.
    setup = '\n'.join(scope(gpu, name) for name in ('std::uint32_t z_max(',
                      'void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {',
                      'std::uint32_t make_setup('))
    tables = gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
    (folder / 'source_over_inputs.inc').write_text(
        f'extern const char kHwShader[] = R"GS({hw})GS";\n'
        f'const char kFixtureSourceMemoryShader[] = R"GS({source_memory})GS";\n'
        'namespace ps2::gs {\nstd::uint8_t g_memory[kMemorySize]{};\n'
        + tables + '\n'.join(scope(gs, name) for name in ('void swizzle_tables(', 'std::uint32_t address32(')) + '\n}\n'
        'namespace { using namespace ps2::gs; unsigned g_clut_slot = 0;\n' + setup + '\n}\n')
    library = (sdk / 'lib/libat1_wgpu_hal.so').resolve(strict=True)
    engine = RUNTIME.parent / 'engine'
    binary = folder / 'source-over'
    subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-DPS2_GPU', '-O1', '-ffp-contract=off',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
                    *['-I' + str(p) for p in (folder, GPU, RUNTIME / 'src', RUNTIME / 'include',
                                              engine / 'include', ROOT / 'native', sdk / 'include')],
                    ROOT / 'tests/pc_scene_source_over_wgpu.cpp', GPU / 'authored_painter.cpp',
                    *(engine / name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp',
                                                 'texture_resource_manager.cpp', 'wgpu_effect.cpp',
                                                 'scene_renderer.cpp', 'hse_geometry.cpp', 'scene_motion.cpp', 'wgpu_scene_playback.cpp', 'motion_presenter.cpp')),
                    library, '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=180)
    bound = dict(zip(('hwdraw.cpp', 'hwdraw.wgsl', 'source_memory.wgsl', 'gpu.cpp', 'gs.cpp'),
                     ((GPU / 'hwdraw.cpp').read_text(), hw, source_memory, gpu, gs)))
    return binary, {name: hashlib.sha256(text.encode()).hexdigest() for name, text in bound.items()}


def replay(binary, case, folder, env):
    width, height, wide, clip, alpha = case
    folder.mkdir()
    proc = subprocess.run([binary, folder, str(width), str(height), str(int(wide)), str(int(clip)), str(alpha)],
                          capture_output=True, text=True, timeout=90, env=env)
    if proc.returncode:
        raise RuntimeError(f'fixture exited {proc.returncode}: {proc.stdout}\n{proc.stderr}')
    passes = [tuple(map(int, m)) for m in re.findall(r'mode=(-?\d+) copies=(\d+) copied_pixels=(\d+)', proc.stdout)]
    assert [m[0] for m in passes] == [-1, 0, 1], proc.stdout
    assert all(m[1:] == (0, 0) for m in passes[1:]), proc.stdout
    stride = (width + 63) & ~63
    blended, *layers = [np.fromfile(folder / f'{i}.rgba', np.uint8).reshape(height, stride, 4)[:, :width]
                        for i in (-1, 0, 1)]
    return blended, layers, passes[0][1:], proc.stdout.splitlines()[0]


def oracle(layers):
    dst = np.broadcast_to(BG, layers[0].shape).copy()
    for layer in layers:
        dst[..., :3] = np.clip(dst[..., :3] + (layer[..., :3].astype(int) - dst[..., :3]) * layer[..., 3:] // 128, 0, 255)
    return dst.astype(np.uint8)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--work-dir', type=Path, required=True)
    p.add_argument('--wgpu-sdk', type=Path, required=True)
    args = p.parse_args()
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    runtime = work / 'xdg'
    runtime.mkdir(mode=0o700)
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(runtime), XDG_CACHE_HOME=str(work / 'cache'))
    binary, hashes = build(work / 'current', args.wgpu_sdk.resolve())
    report = {'sha256': hashes, 'cases': []}
    failures = []
    for i, case in enumerate(CASES):
        actual, layers, (copies, copied), adapter = replay(binary, case, work / f'current-{i}', env)
        expected = oracle(layers)
        width, height, wide, clip, alpha = case
        nonzero = [p[..., 3] != 0 for p in layers]
        assert np.count_nonzero(nonzero[0] & nonzero[1]) > 300, 'layers do not overlap'
        assert any(np.any(p[..., 3] == alpha) for p in layers), 'fixture did not reach the full source factor'
        assert np.all(actual[..., 3] == 0), 'CT24 write unexpectedly changed alpha'
        assert np.array_equal(actual[~(nonzero[0] | nonzero[1])], expected[~(nonzero[0] | nonzero[1])]), 'changed unrelated background'
        error = np.abs(actual.astype(np.int16) - expected)
        row = {'extent': [width, height], 'wide': wide, 'clip': clip, 'vertex_alpha': alpha,
               'overlap': int(np.count_nonzero(nonzero[0] & nonzero[1])), 'copies': copies, 'copied_bytes': 4 * copied,
               'wrong_pixels': int(np.count_nonzero(np.any(error, axis=-1))), 'max_lsb': int(error.max())}
        if row['wrong_pixels'] or copies != 2 or not 0 < copied < width * height // 16:
            failures.append(row)
        report['adapter'] = adapter
        report['cases'].append(row)
        print(json.dumps(row), flush=True)
    (work / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    assert not failures, failures


if __name__ == '__main__':
    main()
