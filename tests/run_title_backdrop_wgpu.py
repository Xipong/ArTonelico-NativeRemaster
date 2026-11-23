#!/usr/bin/env python3
"""Build and run only the headless title renderer using the pinned native WebGPU SDK."""
from argparse import ArgumentParser
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import subprocess

from gs_date24_native import COMPILER, WGPU, POWERSHELL, function, winpath

ROOT = Path(__file__).resolve().parents[1]
R = ROOT / 'upstream/runtime/runtime'
G = R / 'src/gs/gpu'


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument('--linux-library', type=Path, help='path to the pinned Linux libwgpu_native.so')
    parser.add_argument('--source-rgb', type=Path, help='optional private 640x448 RGB24 in 16x16 tile order')
    parser.add_argument('--source-sha256', help='expected SHA-256 from the producer receipt')
    parser.add_argument('--historical-pc', action='store_true', help='compare the old unbounded PC point sampler with whole-image native rendering')
    args = parser.parse_args()
    if bool(args.source_rgb) != bool(args.source_sha256):
        parser.error('--source-rgb and --source-sha256 must be used together')
    if args.source_sha256 and not re.fullmatch('[0-9a-f]{64}', args.source_sha256):
        parser.error('--source-sha256 must be 64 lowercase hexadecimal digits')
    if args.historical_pc and not args.source_rgb:
        parser.error('--historical-pc requires a private source image')
    linux = args.linux_library is not None
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    extra = []
    if args.source_rgb:
        size = 640*448*3
        with args.source_rgb.open('rb') as source:
            rgb = source.read(size+1)
        if len(rgb) != size or hashlib.sha256(rgb).hexdigest() != args.source_sha256:
            parser.error('source image size or SHA-256 does not match the expected tile payload')
        staged = obj/'title-input.rgb'
        with staged.open('xb') as stream:
            stream.write(rgb)
        output = Path(os.environ['AGENT_OUT_DIR'])/'title-comparison'
        output.mkdir()
        extra = [staged, output]
        print(f'Optional title source SHA-256: {args.source_sha256}', flush=True)
    bounds = obj / 'boundaries.cpp'
    existing = (ROOT / 'tests/tim1_gs_gpu_boundaries.cpp').read_text().split('// Experimental hardware raster route')[0]
    bounds.write_text(existing + 'namespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    gs = (R / 'src/gs/gs.cpp').read_text()
    memory = obj / 'memory.cpp'
    memory.write_text('#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\n'
                      'alignas(64) std::uint8_t g_memory[kMemorySize];\nstd::uint32_t g_setup_generation = 0;\n'
                      + gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
                      + ''.join(function(gs, n) for n in ('std::uint32_t bits_per_pixel(', 'void swizzle_tables(',
                                                          'std::uint32_t address32(', 'void mip_levels(')) + '}\n')
    shaders = obj / 'shaders.cpp'
    symbols = [('kHwShader','hwdraw.wgsl'), ('kGsShader','gs.wgsl'), ('kBlitShader','blit.wgsl'),
               ('kWindowUiShader','window_ui.wgsl')]
    shaders.write_text('\n'.join(f'extern const char {sym}[]=R"TITLE({(G/name).read_text()})TITLE";' for sym,name in symbols))
    exe = obj / ('title-wgpu' if linux else 'title-wgpu.exe')
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    if not linux:
        env['TMP'] = env['TEMP'] = winpath(obj)
        env['WSLENV'] = ':'.join([k for k in env.get('WSLENV','').split(':') if k and k.split('/')[0] not in {'TMP','TEMP'}] + ['TMP','TEMP'])
    sources = [ROOT / 'tests/title_backdrop_wgpu.cpp', bounds, shaders, memory]
    sources += [G / (name+'.cpp') for name in ('hwdraw','hwstat','tiles','at1_hd_textures')]
    path = str if linux else winpath
    launch_extra = [path(p) for p in extra] + (['historical-pc'] if args.historical_pc else [])
    compiler = os.environ.get('CXX', 'c++') if linux else str(COMPILER)
    headers = ROOT/'tests/vendor/wgpu-native/include' if linux else WGPU/'include'
    flags = [compiler, '-DPS2_GPU', '-std=c++20', '-O0', '-ffp-contract=off', '-ffunction-sections', '-fdata-sections',
             *['-I'+path(p) for p in (R/'src', R/'include', ROOT/'native', obj, headers)]]
    def compile_one(src):
        target = obj / (src.stem + '.o')
        subprocess.run([*flags, '-c', path(src), '-o', path(target)], check=True, env=env, timeout=180)
        return path(target)
    with ThreadPoolExecutor(max_workers=4) as pool:
        objects = list(pool.map(compile_one, sources))
    if linux:
        library = args.linux_library.resolve(strict=True)
        subprocess.run([compiler, *objects, str(library), '-pthread', '-Wl,-rpath,'+str(library.parent),
                        '-Wl,--gc-sections', '-o', str(exe)], check=True, env=env, timeout=120)
        env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_GPU_SCENE_LOG='1', PS2_SCALE='1',
                   PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0', XDG_RUNTIME_DIR=str(obj))
        if args.historical_pc:
            env['PS2_AT1_TITLE_ORIGINAL'] = 'unclamped'
        launch = [str(exe), *launch_extra]
    else:
        subprocess.run([compiler, '-static-libgcc', '-static-libstdc++', *objects, winpath(WGPU/'lib/libwgpu_native.dll.a'),
                        '-luser32', '-lsynchronization', '-Wl,--gc-sections', '-o', winpath(exe)], check=True, env=env, timeout=120)
        quote = lambda s: "'" + str(s).replace("'", "''") + "'"
        control = "$env:PS2_AT1_TITLE_ORIGINAL='unclamped'; " if args.historical_pc else ""
        script = ("$ErrorActionPreference='Stop'; $env:PS2_GPU_BACKEND='vulkan'; $env:PS2_GPU_SCENE_LOG='1'; " + control +
                  "$env:PS2_GPU_SUBMIT_THREAD='0'; $env:PS2_TILE_THREAD='0'; $env:PATH="
                  + quote(winpath(WGPU/'lib')) + "+';'+$env:PATH; & "
                  + ' '.join(quote(p) for p in [winpath(exe),*launch_extra]) + '; exit $LASTEXITCODE')
        launch = [POWERSHELL, '-NoProfile', '-NonInteractive', '-Command', script]
    proc = subprocess.run(launch, env=env, capture_output=True, text=True, timeout=120)
    print(proc.stdout + proc.stderr, flush=True)
    assert (proc.returncode == 0 and 'PASS neutral parity' in proc.stdout and
            'PASS one-layer RGB parity' in proc.stdout and 'PASS classic title scanout' in proc.stdout and
            'PASS classic raster scanout' in proc.stdout and
            'Validation Error' not in proc.stderr)
    if args.historical_pc:
        assert 'QA restored unmitigated 640x32 CT24 sampling' in proc.stderr


if __name__ == '__main__':
    main()
