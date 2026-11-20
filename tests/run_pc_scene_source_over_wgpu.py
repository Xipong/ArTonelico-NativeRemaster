#!/usr/bin/env python3
"""Replay field-marker packets in the full Linux offscreen PC scene renderer.

The inputs are captured GS registers and geometry with a synthetic atlas/CLUT.
Each layer is also drawn unblended to expose its shaded RGBA. The independent
oracle applies the signed GS blend to those bytes in order. Optional --baseline
builds an unchanged Git revision for matched old/current/offscreen imagery.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

import numpy as np
import wgpu
from wgpu.backends.wgpu_native._ffi import lib_version_info

from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'
GPU = RUNTIME / 'src/gs/gpu'
VENDOR = ROOT / 'tests/vendor/wgpu-native'
CASES = [(640, 448, False, False, 143), (2560, 1440, True, False, 143),
         (1365, 767, True, True, 143), (1365, 767, True, True, 128)]
BG = [30, 76, 159, 0]


def build(folder, revision=None):
    folder.mkdir()

    def source(path):
        if revision is None:
            return path.read_text()
        return subprocess.check_output(['git', '-C', str(ROOT), 'show',
                                        f'{revision}:{path.relative_to(ROOT)}'], text=True)

    hw, gs_shader = source(GPU / 'hwdraw.wgsl'), source(GPU / 'gs.wgsl')
    gpu, gs = source(GPU / 'gpu.cpp'), source(GPU.parent / 'gs.cpp')
    # Reuse the actual packet setup and GS swizzle construction, without
    # linking the canonical GPU producer, EE, audio or window system.
    setup = '\n'.join(scope(gpu, name) for name in ('std::uint32_t z_max(',
                      'void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {',
                      'std::uint32_t make_setup('))
    tables = gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
    (folder / 'source_over_inputs.inc').write_text(
        f'extern const char kHwShader[] = R"GS({hw})GS";\n'
        f'const char kFixtureGsShader[] = R"GS({gs_shader})GS";\n'
        'namespace ps2::gs {\nstd::uint8_t g_memory[kMemorySize]{};\n'
        + tables + scope(gs, 'void swizzle_tables(') + '\n}\n'
        'namespace { using namespace ps2::gs; unsigned g_clut_slot = 0;\n' + setup + '\n}\n')
    cpp = source(GPU / 'hwdraw.cpp')
    (folder / 'hwdraw.cpp').write_text(cpp)
    assert wgpu.__file__ is not None
    library = Path(wgpu.__file__).parent / 'resources/libwgpu_native-release.so'
    assert library.is_file(), library
    binary = folder / 'source-over'
    subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-DPS2_GPU', '-O1', '-ffp-contract=off',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
                    *['-I' + str(p) for p in (folder, GPU, RUNTIME / 'src', RUNTIME / 'include',
                                              ROOT / 'native', VENDOR / 'include')],
                    str(ROOT / 'tests/pc_scene_source_over_wgpu.cpp'), str(library),
                    '-Wl,-rpath,' + str(library.parent), '-o', str(binary)], check=True, timeout=180)
    bound = dict(zip(('hwdraw.cpp', 'hwdraw.wgsl', 'gs.wgsl', 'gpu.cpp', 'gs.cpp'), (cpp, hw, gs_shader, gpu, gs)))
    return binary, {name: hashlib.sha256(text.encode()).hexdigest() for name, text in bound.items()}


def replay(binary, case, folder):
    width, height, wide, clip, alpha = case
    folder.mkdir()
    proc = subprocess.run([str(binary), str(folder), str(width), str(height), str(int(wide)), str(int(clip)), str(alpha)],
                          stdout=subprocess.PIPE, text=True, timeout=90,
                          env={k: v for k, v in os.environ.items() if not k.startswith('PS2_')})
    stdout = proc.stdout
    if proc.returncode:
        raise RuntimeError(f'fixture exited {proc.returncode}: {stdout}')
    passes = [tuple(map(int, m)) for m in re.findall(r'mode=(-?\d+) copies=(\d+) copied_pixels=(\d+)', stdout)]
    assert [m[0] for m in passes] == [-1, 0, 1], stdout
    assert all(m[1:] == (0, 0) for m in passes[1:]), stdout
    stride = (width + 63) & ~63
    blended, *layers = [np.fromfile(folder / f'{i}.rgba', np.uint8).reshape(height, stride, 4)[:, :width]
                        for i in (-1, 0, 1)]
    return blended, layers, passes[0][1:], stdout.splitlines()[0]


def oracle(layers):
    dst = np.broadcast_to(BG, layers[0].shape).copy()
    for layer in layers:
        dst[..., :3] = np.clip(dst[..., :3] + (layer[..., :3].astype(int) - dst[..., :3]) * layer[..., 3:] // 128, 0, 255)
    return dst.astype(np.uint8)


def metrics(im, expected):
    err = np.abs(im.astype(np.int16) - expected)
    return {'wrong_pixels': int(np.count_nonzero(np.any(err, axis=-1))), 'max_lsb': int(err.max())}


def image(path, before, after, expected):
    from PIL import Image, ImageDraw
    ys, xs = np.where(np.any(expected != BG, axis=2))
    crop = np.s_[ys.min()-6:ys.max()+7, xs.min()-6:xs.max()+7, :3]
    delta = np.minimum(255, np.abs(before.astype(np.int16)-after) * 6).astype(np.uint8)
    panels = [Image.fromarray(i[crop]) for i in (before, after, expected, delta)]
    w, h = panels[0].size
    sheet = Image.new('RGB', (w*4, h+23), (25, 25, 25))
    draw = ImageDraw.Draw(sheet)
    for i, (panel, label) in enumerate(zip(panels, ('Before', 'After', 'GS blend oracle', 'Absolute difference x6'))):
        sheet.paste(panel, (i*w, 23))
        draw.text((i*w+3, 4), label, fill=(235, 235, 235))
    sheet.save(path)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--work-dir', type=Path, required=True)
    p.add_argument('--baseline', help='Git revision for a matched before-image/negative control')
    args = p.parse_args()
    expected_pin = json.loads((VENDOR / 'manifest.json').read_text())['wgpu_native']['tag'].removeprefix('v')
    assert '.'.join(map(str, lib_version_info)) == expected_pin, lib_version_info
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    current, hashes = build(work / 'current')
    report = {'wgpu_native': expected_pin, 'sha256': hashes, 'cases': []}
    baseline = None
    if args.baseline:
        baseline, report['baseline_sha256'] = build(work / 'baseline', args.baseline)
    failures = []
    for i, case in enumerate(CASES):
        actual, layers, (copies, copied), adapter = replay(current, case, work / f'current-{i}')
        expected = oracle(layers)
        width, height, wide, clip, alpha = case
        nonzero = [p[..., 3] != 0 for p in layers]
        assert np.count_nonzero(nonzero[0] & nonzero[1]) > 300, 'layers do not overlap'
        assert any(np.any(p[..., 3] == alpha) for p in layers), 'fixture did not reach the full GS factor'
        assert np.all(actual[..., 3] == 0), 'CT24 write unexpectedly changed alpha'
        assert np.array_equal(actual[~(nonzero[0] | nonzero[1])], expected[~(nonzero[0] | nonzero[1])]), 'changed unrelated background'
        row = {'extent': [width, height], 'wide': wide, 'clip': clip, 'vertex_alpha': alpha,
               'pixels': width * height, 'overlap': int(np.count_nonzero(nonzero[0] & nonzero[1])),
               'copies': copies, 'copied_bytes': 4 * copied, 'after': metrics(actual, expected)}
        if alpha > 128:
            if row['after']['wrong_pixels'] or copies != 2 or not 0 < copied < width * height // 16:
                failures.append(row)
        else:
            assert copies == copied == 0, row  # ordinary blend remains on the old WebGPU route
        if baseline is not None:
            old, old_layers, old_copy, _ = replay(baseline, case, work / f'baseline-{i}')
            assert all(np.array_equal(a, b) for a, b in zip(layers, old_layers)), 'source shading/coverage changed'
            assert old_copy == (0, 0), old_copy
            row['before'] = metrics(old, expected)
            if alpha > 128:
                assert row['before']['wrong_pixels'] > 300 and row['before']['max_lsb'] > 8, row
            else:
                assert np.array_equal(old, actual), 'ordinary alpha blend changed'
            if i == 1:
                image(work / 'source-over-comparison.png', old, actual, expected)
        report['adapter'] = adapter
        report['cases'].append(row)
        print(json.dumps(row), flush=True)
    (work / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    assert not failures, failures


if __name__ == '__main__':
    main()
