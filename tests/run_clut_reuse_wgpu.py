#!/usr/bin/env python3
"""Compare production locale CLUT reuse with the existing observer on Vulkan.

Uses generated palette data and a tiny private locale directory; no retail
files, game window or benchmark-specific production switch. Both processes use
the same diagnostic submission policy. Timings describe this workload only.
"""
import argparse
import ctypes
import hashlib
from importlib import import_module
import json
import os
from pathlib import Path
import struct
import subprocess

from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--source-root', type=Path, default=ROOT)
    parser.add_argument('--wgpu-library', type=Path)
    args = parser.parse_args()
    source, work = args.source_root.resolve(), args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    runtime = source / 'upstream/runtime/runtime'
    gpu = runtime / 'src/gs/gpu'
    pin = json.loads((source / 'tests/vendor/wgpu-native/manifest.json').read_text())['wgpu_native']['tag'].removeprefix('v')
    library = args.wgpu_library.resolve(strict=True) if args.wgpu_library else Path(import_module('wgpu').__file__).parent / 'resources/libwgpu_native-release.so'
    version = ctypes.CDLL(str(library)).wgpuGetVersion
    version.restype = ctypes.c_uint32
    encoded = version()
    actual = '.'.join(str((encoded >> shift) & 255) for shift in (24, 16, 8, 0))
    if actual != pin:
        raise RuntimeError(f'WGPU SDK mismatch: {actual} != {pin}')

    # Link the production address tables and shaders without an EE scheduler.
    gs = (runtime / 'src/gs/gs.cpp').read_text()
    memory = work / 'memory.cpp'
    memory.write_text('#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\n'
                      'alignas(64) std::uint8_t g_memory[kMemorySize];\nstd::uint32_t g_setup_generation = 0;\n'
                      + gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
                      + '\n'.join(scope(gs, sig) for sig in ('std::uint32_t bits_per_pixel(', 'void swizzle_tables(', 'std::uint32_t address32(', 'void mip_levels(')) + '\n}\n')
    boundary = work / 'boundaries.cpp'
    boundary.write_text((source / 'tests/tim1_gs_gpu_boundaries.cpp').read_text().split('// Experimental hardware raster route')[0]
                        + 'namespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    shaders = work / 'shaders.cpp'
    symbols = (('kHwShader', 'hwdraw.wgsl'), ('kGsShader', 'gs.wgsl'), ('kBlitShader', 'blit.wgsl'), ('kWindowUiShader', 'window_ui.wgsl'))
    shaders.write_text('\n'.join(f'extern const char {name}[]=R"CLUT_GPU({(gpu / filename).read_text()})CLUT_GPU";' for name, filename in symbols))
    locale = work / 'locale'
    locale.mkdir(exist_ok=True)
    header = bytearray(128)
    header[:4] = b'DDS '
    for offset, value in ((4, 124), (8, 0x100f), (12, 1), (16, 1), (20, 4), (76, 32), (80, 0x41), (88, 32),
                          (92, 0xff), (96, 0xff00), (100, 0xff0000), (104, 0xff000000), (108, 0x1000)):
        struct.pack_into('<I', header, offset, value)
    (locale / '0000000000000001-00000000.dds').write_bytes(header + b'\x10\x20\x30\x80')

    fixture = ROOT / 'tests/clut_reuse_wgpu.cpp'
    inputs = [gpu / 'gpu.cpp', gpu / 'at1_hd_gpu.inc', gpu / 'at1_hd_textures.cpp', fixture, Path(__file__)]
    inputs += [gpu / filename for _, filename in symbols]
    hashes = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in inputs}
    binary = work / 'clut-reuse'
    command = [os.environ.get('CXX', 'g++'), '-std=c++20', '-DPS2_GPU', '-O1', '-ffp-contract=off',
               '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
               *['-I' + str(p) for p in (runtime / 'src', runtime / 'include', source / 'native', source / 'tests/vendor/wgpu-native/include')],
               str(fixture), str(boundary), str(shaders), str(memory),
               *[str(gpu / (name + '.cpp')) for name in ('hwdraw', 'hwstat', 'tiles', 'at1_hd_textures')],
               str(library), '-Wl,-rpath,' + str(library.parent), '-o', str(binary)]
    report = {'scope': 'Offscreen generated CLUT workload; no Windows game-frame timing claim.',
              'wgpu_native': pin, 'sha256': hashes, 'cases': [], 'status': 'building', 'command': command}
    receipt = work / 'clut-reuse-report.json'
    try:
        subprocess.run(command, check=True, timeout=240)
        env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
        env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_MIPMAP='0',
                   PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0', PS2_HITCH_LOG='50',
                   PS2_AT1_TEXTURE_LOCALE_ROOT=str(locale))
        env.setdefault('XDG_RUNTIME_DIR', str(work))
        for mode in ('control', 'reuse'):
            case_env = env | {'PS2_CLUT_OBSERVE_REUSE': str(int(mode == 'control'))}
            proc = subprocess.run([str(binary)], env=case_env, text=True, capture_output=True, timeout=180)
            print(proc.stdout + proc.stderr, end='', flush=True)
            rows = [json.loads(line.removeprefix('RESULT ')) for line in proc.stdout.splitlines() if line.startswith('RESULT ')]
            report['cases'].append({'mode': mode, 'exit': proc.returncode, 'measurements': rows, 'stdout': proc.stdout, 'stderr': proc.stderr})
            if proc.returncode or len(rows) != 6 or 'PASS production CLUT reuse:' not in proc.stdout:
                raise RuntimeError(f'{mode}: production GPU palette regression failed; see receipt')
        if any(hashlib.sha256(Path(path).read_bytes()).hexdigest() != digest for path, digest in hashes.items()):
            raise RuntimeError('A bound source changed during GPU verification')
        report['status'] = 'passed'
    except Exception as error:
        report.update(status='failed', error=str(error))
        raise
    finally:
        receipt.write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
