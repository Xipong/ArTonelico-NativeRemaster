#!/usr/bin/env python3
"""Offscreen PC scene proof: private retail GS geometry, seeded textures/CLUTs."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess

import numpy as np
from gs_date24_native import COMPILER, WGPU, POWERSHELL, function, winpath
from run_render_percent_wgpu import reduce_axis

ROOT = Path(__file__).resolve().parents[1]
R = ROOT / 'upstream/runtime/runtime'
G = R / 'src/gs/gpu'
REGS = 'attr xyoffset scissor tex0 tex1 clamp alpha test frame zbuf texa pabe fba colclamp scanmsk'.split()


def check_native_canvases(base, actual, w, h):
    """Independent physical-sample integral and ordered straight-alpha blend."""
    expected = base.copy()
    sx, sy = 640 / w, 448 / h
    area = sx * sy

    def blend(x, y, rgb, alpha):
        dst = expected[y, x, :3].astype(np.int32)
        expected[y, x, :3] = dst + ((np.asarray(rgb) - dst) * alpha // 128)

    def overlap(lo, hi, start, end):
        return max(0, min(hi, end) - max(lo, start))

    def box_pixels(left, top, right, bottom):
        for y in range(int(top / sy), min(h, int(np.ceil(bottom / sy)))):
            for x in range(int(left / sx), min(w, int(np.ceil(right / sx)))):
                yield x, y

    for x, y in box_pixels(149, 11, 153, 15):
        if not (150 <= (x + 0.5) * sx < 153 and 12 <= (y + 0.5) * sy < 15):
            continue
        color = np.zeros(3, dtype=np.float64)
        alpha = 0.0
        for iy in range(16):
            wy = overlap(y * sy, (y + 1) * sy, 11 + iy / 4, 11 + (iy + 1) / 4)
            if not wy:
                continue
            for ix in range(16):
                wx = overlap(x * sx, (x + 1) * sx, 149 + ix / 4, 149 + (ix + 1) / 4)
                opacity = 0 if (ix + iy) % 3 == 0 else 128 if ix % 2 else 73
                weight = wx * wy * opacity
                color += np.array([ix * 9, iy * 13, 227]) * weight
                alpha += weight
        if alpha:
            blend(x, y, np.floor(color / alpha + 0.5).astype(int), int(alpha / area + 0.5))

    ink = {}
    for gx, gy in ((5, 4), (7, 18)):
        left, right = 80 + 0.75 * (89 + gx), 80 + 0.75 * (89 + gx + 14)
        top, bottom = 8 + gy, 8 + gy + 14
        for x, y in box_pixels(left, top, right, bottom):
            coverage = overlap(x * sx, (x + 1) * sx, left, right) * overlap(y * sy, (y + 1) * sy, top, bottom)
            ink[x, y] = ink.get((x, y), 0) + coverage
    for (x, y), coverage in ink.items():
        blend(x, y, [255] * 3, int(coverage * 97 / area + 0.5))

    changes = np.any(expected != base, axis=2)
    assert np.count_nonzero(changes) > 1000
    assert np.array_equal(actual[~changes], base[~changes]), "canvas touched pixels beyond its owned coverage"
    error = np.abs(actual[changes].astype(np.int16) - expected[changes])
    # Fractional coverage at half-alpha ties can differ by one opacity step
    # under f32 and the signed /128 multiply can map that to two color levels.
    assert int(np.max(error)) <= 2, (int(np.max(error)), np.count_nonzero(error > 2))
    return int(np.count_nonzero(changes)), int(np.max(error))


def check_point_atlas(actual, width, height):
    """Independent retail half-open coverage and continuous host point sampling."""
    sx = (np.arange(width) + 0.5) * 640 / width
    sy = (np.arange(height) + 0.5) * 448 / height

    def axis(samples, start, stop, first_uv, last_uv):
        # Visit every originally covered GS pixel, independently of the
        # endpoint-only optimization used by the runtime.
        guest_pixels = range(int(np.ceil(min(start, stop))), int(np.ceil(max(start, stop))))
        valid = [int(np.floor(first_uv + (last_uv-first_uv) * (pixel-start)/(stop-start))) for pixel in guest_pixels]
        src = first_uv + (last_uv-first_uv) * (samples-start)/(stop-start)
        eligible = np.flatnonzero((samples > min(start, stop) + 0.01) & (samples < max(start, stop) - 0.01)
                                  & (np.abs(src-np.round(src)) > 0.0002))
        nearest = np.floor(src[eligible]).astype(int)
        return eligible, nearest, np.clip(nearest, min(valid), max(valid))

    cases = (
        ((180, 189, 1.5, 10.5), (140, 153, 1.5, 14.5)),
        ((211.25, 217.75, 13.5, 4.5), (142.375, 151.625, 14.5, 0.5)),
        ((244.75, 222.125, 13.5, 0.5), (151.625, 142.375, 0.5, 14.5)),
        ((250.125, 280.875, 8.5, 10.5), (140.25, 150.25, 8.5, 2.5)),
        ((295.25, 307.25, 2.5, 14.5), (141, 150, 3.5, 12.5)),
    )
    changed = unaltered = 0
    for xs, ys in cases:
        x, u_old, u = axis(sx, *xs)
        y, v_old, v = axis(sy, *ys)
        index = v[:, None] * 16 + u
        expect = np.stack(((index*47)&255, (index*137)&255, (index*71)&255), axis=-1)
        read = actual[y[:, None], x, :3]
        disagreement = np.count_nonzero(np.any(read != expect, axis=2))
        assert not disagreement, (xs, ys, disagreement, read[0,0], expect[0,0])
        fringe = np.count_nonzero((u_old != u)[None, :] | (v_old != v)[:, None])
        changed += fringe
        unaltered += index.size-fringe
    assert changed >= 100 and unaltered >= 2000
    return int(changed), int(unaltered)


def painter_sources(obj):
    bounds = obj/'boundaries.cpp'
    existing = (ROOT/'tests/tim1_gs_gpu_boundaries.cpp').read_text().split('// Experimental hardware raster route')[0]
    bounds.write_text(existing + 'namespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    # Link real address tables without pulling the EE scheduler/window glue
    # into a renderer-only executable (MinGW keeps exported GS entrypoints).
    gs = (R/'src/gs/gs.cpp').read_text()
    memory = obj/'memory.cpp'
    memory.write_text('#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\n'
                      'alignas(64) std::uint8_t g_memory[kMemorySize];\nstd::uint32_t g_setup_generation = 0;\n'
                      + gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
                      + function(gs,'std::uint32_t bits_per_pixel(') + function(gs,'void swizzle_tables(')
                      + function(gs,'std::uint32_t address32(') + function(gs,'void mip_levels(') + '}\n')
    shaders = obj/'shaders.cpp'
    symbols = [('kHwShader','hwdraw.wgsl'), ('kSourceMemoryShader','source_memory.wgsl'),
               ('kBlitShader','blit.wgsl'), ('kWindowUiShader','window_ui.wgsl')]
    shaders.write_text('\n'.join(f'extern const char {sym}[]=R"PCSCENE({(G/name).read_text()})PCSCENE";' for sym,name in symbols))
    sources = [ROOT/'tests/pc_scene_wgpu.cpp', bounds, shaders, memory]
    sources += [G/(name+'.cpp') for name in ('hwdraw','hwstat','at1_hd_textures')]
    sources += [R.parent/'engine'/name for name in ('scene_motion.cpp', 'wgpu_scene_playback.cpp', 'motion_presenter.cpp')]
    return sources


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path, nargs='?', help='private native.log with the complete retail battle draw trace for frame 27998')
    parser.add_argument('--title-strips', action='store_true', help='asset-free CT24 title seam and intentional repeat regression')
    args = parser.parse_args()
    if args.title_strips == (args.trace is not None):
        parser.error('provide either the retail trace or --title-strips')
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    draws = obj/'draws.txt'
    report = {'textures': 'deterministic test data, not retail artwork', 'cases': []}
    if args.trace is not None:
        trace = args.trace.read_bytes()
        records = [json.loads(line.partition(b' ')[2]) for line in trace.splitlines() if line.startswith(b'[gs-raw] ')]
        assert len(records) == 635 and all(r['render_frame'] == 27998 and r['primitive'] == i and r['admitted_by_draw_filter'] for i, r in enumerate(records))
        def words(r):
            vs = r['vertices']
            return [*(r[k] for k in REGS), len(vs), *(x for v in vs for k in ('xyz','uv','rgba','stq_bits','fog') for x in (v[k] if k != 'fog' else [v[k]]))]
        draws.write_text(f'{len(records)}\n' + '\n'.join(' '.join(map(str, words(r))) for r in records) + '\n')
        report.update(trace_sha256=hashlib.sha256(trace).hexdigest(), draw_records=len(records))
    sources = painter_sources(obj)
    exe = obj/'pc-scene.exe'
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env['TMP'] = env['TEMP'] = winpath(obj)
    env['WSLENV'] = ':'.join([k for k in env.get('WSLENV','').split(':') if k and k.split('/')[0] not in {'TMP','TEMP'}] + ['TMP','TEMP'])
    flags = [str(COMPILER), '-DPS2_GPU', '-std=c++20', '-O0', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections',
             *['-I'+winpath(p) for p in (R/'src',R/'include',R.parent/'engine/include',ROOT/'native',obj,WGPU/'include')]]
    def compile_one(src):
        target = obj/(src.stem+'.o')
        subprocess.run([*flags,'-c',winpath(src),'-o',winpath(target)],check=True,env=env,timeout=180)
        return winpath(target)
    with ThreadPoolExecutor(max_workers=4) as pool:
        objects = list(pool.map(compile_one,sources))
    subprocess.run([str(COMPILER),'-static-libgcc','-static-libstdc++',*objects,winpath(WGPU/'lib/libwgpu_native.dll.a'),
                    '-luser32','-lsynchronization','-Wl,--gc-sections','-o',winpath(exe)],check=True,env=env,timeout=120)
    quote = lambda s: "'" + str(s).replace("'", "''") + "'"

    for pct,w,h in ((100,2560,1440),(125,3200,1800)):
        dst = obj/str(pct)
        script = ("$ErrorActionPreference='Stop'; $env:PS2_GPU_SCENE_LOG='1'; $env:PS2_GPU_BACKEND='vulkan'; "
                  "$env:PS2_GPU_SUBMIT_THREAD='0'; $env:PS2_TILE_THREAD='0'; " + f"$env:PS2_SCALE='{1 if args.title_strips else 4 if pct == 100 else 5}'; "
                  + '$env:PATH=' + quote(winpath(WGPU/'lib')) + "+';'+$env:PATH; & ")
        script += ' '.join(map(quote,[winpath(exe), '--title-strips' if args.title_strips else winpath(draws), pct, winpath(dst)]))
        proc = subprocess.run([POWERSHELL,'-NoProfile','-NonInteractive','-Command', script+'; exit $LASTEXITCODE'], env=env, capture_output=True, text=True, timeout=120)
        print(proc.stdout+proc.stderr, flush=True)
        marker = 'title strips' if args.title_strips else 'retail draw replay'
        assert proc.returncode == 0 and f'PASS {marker} {w}x{h}' in proc.stdout and 'Validation Error' not in proc.stderr
        if args.title_strips:
            report['cases'].append({'percent':pct, 'extent':[w,h], 'native':proc.stdout.splitlines()})
            continue
        shape = (h, (w + 63) // 64 * 64, 4)
        raster = np.fromfile(f'{dst}-raw.rgba', np.uint8).reshape(shape)[:, :w]
        point_atlas = np.fromfile(f'{dst}-point-atlas.rgba', np.uint8).reshape(shape)[:, :w]
        clamped, unchanged = check_point_atlas(point_atlas, w, h)
        baseline = np.fromfile(f'{dst}-base.rgba', np.uint8).reshape(shape)[:, :w]
        canvas_pixels, canvas_error = check_native_canvases(baseline, raster, w, h)
        raster = raster[:, :, :3]
        stock_probe = np.fromfile(f'{dst}-stock-probe.rgba', np.uint8).reshape(shape)[:, :w]
        rgba8_probe = np.fromfile(f'{dst}-rgba8-probe.rgba', np.uint8).reshape(shape)[:, :w]
        sx = (np.arange(w) + 0.5) * 640 / w
        sy = (np.arange(h) + 0.5) * 448 / h
        inside = ((sy >= 80) & (sy < 118))[:, None] & ((sx >= 120) & (sx < 172))
        change = np.any(rgba8_probe[..., :3] != stock_probe[..., :3], axis=2)
        assert np.count_nonzero(change) > 1000
        assert np.array_equal(rgba8_probe[~inside], stock_probe[~inside]), "replacement touched unrelated scene pixels"
        ix = (sx-120)*32/52 - 0.5
        iy = (sy-80)*32/38 - 0.5
        middle = ((iy >= 1) & (iy <= 30))[:, None] & ((ix >= 1) & (ix <= 30))
        expected_r = np.broadcast_to(np.floor(20 + 6 * ix + 0.5), (h, w))
        expected_g = np.broadcast_to(np.floor(40 + 4 * iy[:, None] + 0.5), (h, w))
        assert np.max(np.abs(rgba8_probe[..., 0][middle]-expected_r[middle])) <= 1
        assert np.max(np.abs(rgba8_probe[..., 1][middle]-expected_g[middle])) <= 1
        assert np.all(rgba8_probe[..., 2][middle] == 176)
        screen = np.fromfile(f'{dst}-screen.rgba',np.uint8).reshape(1440,2560,4)[...,:3]
        # Baseline negative control: replication of a 640x448 framebuffer
        # cannot have different pixels within a single guest pixel footprint.
        ys = np.floor((np.arange(h)+0.5)*448/h).astype(int)
        xs = np.floor((np.arange(w)+0.5)*640/w).astype(int)
        yd, xd = ys[1:] == ys[:-1], xs[1:] == xs[:-1]
        delta = np.max(np.abs(np.diff(raster.astype(np.int16),axis=1)),axis=2)[:,xd]
        split = int(np.count_nonzero(delta > 16)) + int(np.count_nonzero(np.max(np.abs(np.diff(raster.astype(np.int16),axis=0)),axis=2)[yd,:] > 16))
        assert split > 500
        error = float(np.max(np.abs(screen - reduce_axis(reduce_axis(raster,2560,1),1440,0))))
        assert error <= 1.001, error
        report['cases'].append({'percent':pct, 'extent':[w,h], 'same_guest_pixel_neighbor_changes':split, 'resolve_max_lsb':error, 'canvas_pixels':canvas_pixels, 'canvas_max_lsb':canvas_error, 'rgba8_changed_pixels':int(np.count_nonzero(change)), 'atlas_boundary_samples':clamped, 'atlas_interior_samples':unchanged, 'native':proc.stdout.splitlines()})
    print(json.dumps(report,indent=2))


if __name__ == '__main__':
    main()
