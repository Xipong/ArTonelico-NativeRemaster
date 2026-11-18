#!/usr/bin/env python3
"""Run the complete production GS raster, display and blit shaders on Windows Vulkan, offscreen."""
import hashlib
import json
import os
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image

from gs_date24_native import COMPILER, WGPU, POWERSHELL, function, winpath

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def reduce_axis(pixels, n, axis):
    # Independent separable rational-coverage oracle. A pixel covers 1/n of
    # the axis; source and destination intervals share an integer denominator.
    pixels = np.moveaxis(pixels, axis, 0)
    m = pixels.shape[0]
    lo = np.arange(n, dtype=np.int64) * m
    hi = lo + m
    start = lo // n
    result = np.zeros((n,) + pixels.shape[1:])
    for delta in range((m + n - 1) // n + 1):
        i = start + delta
        overlap = np.maximum(0, np.minimum(hi, (i + 1) * n) - np.maximum(lo, i * n))
        result += pixels[np.minimum(i, m - 1)] * (overlap / m).reshape((n,) + (1,) * (pixels.ndim - 1))
    return np.moveaxis(result, 0, axis)


def main():
    out, obj = (Path(os.environ[k]) for k in ('AGENT_OUT_DIR', 'AGENT_OBJ_DIR'))
    gs = RUNTIME / 'src/gs/gs.cpp'
    renderer = RUNTIME / 'src/gs/gpu'
    shader, blit = (renderer / name for name in ('gs.wgsl', 'blit.wgsl'))
    fixture = ROOT / 'tests/render_percent_wgpu.cpp'
    source = gs.read_text()
    start = source.index('std::uint32_t g_off32[')
    memory = ('#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\n'
              'alignas(64) std::uint8_t g_memory[kMemorySize];\n')
    memory += source[start:source.index('void raise(std::uint32_t bit)', start)]
    memory += function(source, 'void swizzle_tables(')
    (obj / 'render_gs_memory.inc').write_text(memory + '}\n')
    bin_path = obj / 'render-percent-wgpu.exe'
    env = os.environ.copy()
    env['TEMP'] = env['TMP'] = winpath(obj)
    env['WSLENV'] = ':'.join([k for k in env.get('WSLENV', '').split(':')
                              if k and k.split('/')[0] not in {'TEMP', 'TMP'}] + ['TEMP', 'TMP'])
    subprocess.run([str(COMPILER), '-std=c++20', '-O2', '-ffp-contract=off', '-static-libgcc', '-static-libstdc++',
                    '-I' + winpath(RUNTIME / 'src'), '-I' + winpath(RUNTIME / 'include'), '-I' + winpath(obj),
                    '-I' + winpath(WGPU / 'include'), winpath(fixture), winpath(WGPU / 'lib/libwgpu_native.dll.a'),
                    '-o', winpath(bin_path)], check=True, env=env, timeout=180)
    inputs = (gs, shader, blit, renderer / 'gpu.cpp', renderer / 'setup.hpp', fixture, Path(__file__),
              RUNTIME / 'include/ps2/native_video.hpp', WGPU / 'lib/wgpu_native.dll')
    sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    binding = {str(p.relative_to(ROOT) if p.is_relative_to(ROOT) else p): sha(p) for p in inputs}
    photos = {}
    report = {'scope': 'synthetic progressive CT32 triangle, complete production raster/display/blit WGSL; not live-game FPS or VFX acceptance',
              'input_sha256': binding, 'cases': []}
    quote = lambda s: "'" + str(s).replace("'", "''") + "'"
    foreground = np.array([240, 196, 73])
    for percent, scale, label, w, h in [(0, 1, 'legacy-1x', 2560, 1440), (100, 4, 'qhd-100', 2560, 1440),
                                          (125, 5, 'qhd-125', 2560, 1440), (100, 4, 'mixed', 2688, 1760),
                                          (100, 4, 'unity', 2560, 1792)]:
        prefix = obj / label
        script = "$ErrorActionPreference='Stop'; $env:PATH=" + quote(winpath(WGPU / 'lib')) + "+';'+$env:PATH; & "
        script += ' '.join(map(quote, [winpath(bin_path), winpath(shader), winpath(blit), winpath(prefix), percent, w, h]))
        proc = subprocess.run([POWERSHELL, '-NoProfile', '-NonInteractive', '-Command', script + '; exit $LASTEXITCODE'],
                              env=env, capture_output=True, text=True, timeout=120)
        print(proc.stdout + proc.stderr, flush=True)
        marker = f'PASS complete raster/display/blit percent={percent} scale={scale} GS={640 * scale}x{448 * scale} output={w}x{h} api_errors=0'
        assert proc.returncode == 0 and marker in proc.stdout
        raster = np.fromfile(f'{prefix}-raster.rgba', np.uint8).reshape(448 * scale, 640 * scale, 4)
        screen = np.fromfile(f'{prefix}-screen.rgba', np.uint8).reshape(h, w, 4)
        assert np.all(raster[..., 3] == 255) and np.all(screen[..., 3] == 255)
        assert np.all((raster[..., :3] == 0).all(axis=-1) | (raster[..., :3] == foreground).all(axis=-1))
        assert 60_000 * scale ** 2 < np.count_nonzero(raster[..., 0]) < 90_000 * scale ** 2
        footprint = (raster[..., 0] != 0).reshape(448, scale, 640, scale).sum(axis=(1, 3))
        split = int(np.count_nonzero((footprint > 0) & (footprint < scale ** 2)))
        case = {'percent': percent or None, 'grid': scale, 'raster': [640 * scale, 448 * scale],
                'out': [w, h], 'logical_pixels_with_mixed_subsample_coverage': split,
                'partial_out_pixels': int(np.count_nonzero((screen[..., 0] > 0) & (screen[..., 0] < foreground[0]))),
                'native': proc.stdout.splitlines()}
        if label == 'unity':
            assert np.array_equal(screen, raster)
            case['unity_exact'] = True
        elif percent:
            # One channel is enough to recover the resolved mixture of this
            # palette's two colors; verify every RGB value against the mixture.
            area_red = reduce_axis(reduce_axis(raster[..., 0], w, 1), h, 0)
            error = float(np.max(np.abs(screen[..., :3] - (area_red[..., None] / foreground[0]) * foreground)))
            assert split > 500 and case['partial_out_pixels'] > 500 and error <= 1.001, (split, error)
            case['area_max_error_lsb_full_frame'] = error
        if (w, h) == (2560, 1440):
            photos[label] = screen
            Image.fromarray(screen).save(out / f'{label}.png')
        report['cases'].append(case)
    low, qhd, ssaa = (photos[k] for k in ('legacy-1x', 'qhd-100', 'qhd-125'))
    diff = np.max(np.abs(qhd[..., :3].astype(np.int16) - low[..., :3]), axis=2)
    aa_diff = np.max(np.abs(qhd[..., :3].astype(np.int16) - ssaa[..., :3]), axis=2)
    assert np.count_nonzero(diff > 2) > 2500 and np.count_nonzero(aa_diff > 2) > 500
    report['qhd_vs_1x_pixels_changed_by_gt_2lsb'] = int(np.count_nonzero(diff > 2))
    report['qhd_vs_125_pixels_changed_by_gt_2lsb'] = int(np.count_nonzero(aa_diff > 2))
    Image.fromarray(np.clip(diff * 3, 0, 255).astype(np.uint8)).save(out / 'qhd-vs-legacy-diff.png')
    assert all(binding[str(p.relative_to(ROOT) if p.is_relative_to(ROOT) else p)] == sha(p) for p in inputs)
    (out / 'render-percent.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report['cases'], indent=2))


if __name__ == '__main__':
    main()
