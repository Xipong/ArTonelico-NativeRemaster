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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path, help='private native.log with the complete retail battle draw trace for frame 27998')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    trace = args.trace.read_bytes()
    records = [json.loads(line.partition(b' ')[2]) for line in trace.splitlines() if line.startswith(b'[gs-raw] ')]
    assert len(records) == 635 and all(r['render_frame'] == 27998 and r['primitive'] == i and r['admitted_by_draw_filter'] for i, r in enumerate(records))
    def words(r):
        vs = r['vertices']
        return [*(r[k] for k in REGS), len(vs), *(x for v in vs for k in ('xyz','uv','rgba','stq_bits','fog') for x in (v[k] if k != 'fog' else [v[k]]))]
    draws = obj/'draws.txt'
    draws.write_text(f'{len(records)}\n' + '\n'.join(' '.join(map(str, words(r))) for r in records) + '\n')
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
    symbols = [('kHwShader','hwdraw.wgsl'), ('kHwSyncShader','hwdraw_sync.wgsl'), ('kCacheShader','hwcache.wgsl'), ('kGsShader','gs.wgsl'), ('kBlitShader','blit.wgsl')]
    shaders.write_text('\n'.join(f'extern const char {sym}[]=R"PCSCENE({(G/name).read_text()})PCSCENE";' for sym,name in symbols))
    exe = obj/'pc-scene.exe'
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env['TMP'] = env['TEMP'] = winpath(obj)
    env['WSLENV'] = ':'.join([k for k in env.get('WSLENV','').split(':') if k and k.split('/')[0] not in {'TMP','TEMP'}] + ['TMP','TEMP'])
    sources = [ROOT/'tests/pc_scene_wgpu.cpp', bounds, shaders, memory]
    sources += [G/(name+'.cpp') for name in ('hwdraw','hwcache','hwstat','tiles','at1_hd_textures')]
    flags = [str(COMPILER), '-DPS2_GPU', '-std=c++20', '-O0', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections',
             *['-I'+winpath(p) for p in (R/'src',R/'include',ROOT/'native',obj,WGPU/'include')]]
    def compile_one(src):
        target = obj/(src.stem+'.o')
        subprocess.run([*flags,'-c',winpath(src),'-o',winpath(target)],check=True,env=env,timeout=180)
        return winpath(target)
    with ThreadPoolExecutor(max_workers=4) as pool:
        objects = list(pool.map(compile_one,sources))
    subprocess.run([str(COMPILER),'-static-libgcc','-static-libstdc++',*objects,winpath(WGPU/'lib/libwgpu_native.dll.a'),
                    '-luser32','-lsynchronization','-Wl,--gc-sections','-o',winpath(exe)],check=True,env=env,timeout=120)
    quote = lambda s: "'" + str(s).replace("'", "''") + "'"
    report = {'trace_sha256': hashlib.sha256(trace).hexdigest(), 'draw_records': len(records), 'textures': 'deterministic test data, not retail artwork', 'cases': []}
    for pct,w,h in ((100,2560,1440),(125,3200,1800)):
        dst = obj/str(pct)
        script = ("$ErrorActionPreference='Stop'; $env:PS2_GPU_SCENE_LOG='1'; $env:PS2_GPU_BACKEND='vulkan'; "
                  "$env:PS2_GPU_SUBMIT_THREAD='0'; $env:PS2_TILE_THREAD='0'; " + f"$env:PS2_SCALE='{4 if pct == 100 else 5}'; "
                  + '$env:PATH=' + quote(winpath(WGPU/'lib')) + "+';'+$env:PATH; & ")
        script += ' '.join(map(quote,[winpath(exe), winpath(draws), pct, winpath(dst)]))
        proc = subprocess.run([POWERSHELL,'-NoProfile','-NonInteractive','-Command', script+'; exit $LASTEXITCODE'], env=env, capture_output=True, text=True, timeout=120)
        print(proc.stdout+proc.stderr, flush=True)
        assert proc.returncode == 0 and f'PASS retail draw replay {w}x{h}' in proc.stdout and 'Validation Error' not in proc.stderr
        raster = np.fromfile(f'{dst}-raw.rgba',np.uint8).reshape(h,(w+63)//64*64,4)[:,:w,:3]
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
        report['cases'].append({'percent':pct, 'extent':[w,h], 'same_guest_pixel_neighbor_changes':split, 'resolve_max_lsb':error, 'native':proc.stdout.splitlines()})
    print(json.dumps(report,indent=2))


if __name__ == '__main__':
    main()
