#!/usr/bin/env python3
"""Check ordered CT24 upload batching through the production offscreen renderer.

Runs complete source-memory upload/canvas shaders and hwdraw.cpp, using synthetic RGB
and an independently patterned native attachment. No retail assets or window.
Missing Vulkan/WGPU or mismatched SDK versions are failures, never skipped.
With --dialogue-canvases, consume actual edited-dialogue AOT captures instead,
preserving source positions and checking current and retained native scene pixels.
"""
import argparse
import ctypes
import hashlib
from importlib import import_module
import json
import os
from pathlib import Path
import subprocess


from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[1]
CASES = ((1, 640, 448, False), (2, 1365, 767, False), (3, 1365, 767, True))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--source-root', type=Path, default=ROOT,
                        help='Production checkout to test; fixtures remain from this checkout.')
    parser.add_argument('--wgpu-library', type=Path, help='Pinned standalone Linux wgpu-native shared library.')
    parser.add_argument('--dialogue-canvases', type=Path,
                        help='AT1_DIALOGUE_CANVASES output from test_native_dialogue_recovery.py.')
    args = parser.parse_args()
    source = args.source_root.resolve()
    runtime = source / 'upstream/runtime/runtime'
    gpu = runtime / 'src/gs/gpu'
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    pin = json.loads((source / 'tests/vendor/wgpu-native/manifest.json').read_text())['wgpu_native']['tag'].removeprefix('v')
    if args.wgpu_library:
        library = args.wgpu_library.resolve(strict=True)
    else:
        module_file = import_module('wgpu').__file__
        if not module_file:
            raise RuntimeError('Cannot locate the wgpu Python package library.')
        library = Path(module_file).parent / 'resources/libwgpu_native-release.so'
    if not library.is_file():
        raise RuntimeError(f'Missing Linux WGPU library: {library}')
    version = ctypes.CDLL(str(library)).wgpuGetVersion
    version.argtypes = []
    version.restype = ctypes.c_uint32
    encoded = version()
    actual = '.'.join(str((encoded >> shift) & 255) for shift in (24, 16, 8, 0))
    if actual != pin:
        raise RuntimeError(f'WGPU SDK mismatch: {actual} != {pin}')
    inputs = [gpu / name for name in ('hwdraw.cpp', 'hwdraw.hpp', 'hwdraw.wgsl', 'source_memory.wgsl')]
    inputs += [runtime / 'src/gs/gs.cpp', ROOT / 'tests/pc_scene_ct24_batch_wgpu.cpp', Path(__file__)]
    inputs += [ROOT / 'tests/native_dialogue_canvas_wgpu.inc']
    engine = source / 'upstream/runtime/engine'
    dependencies = [gpu / 'authored_painter.cpp',
                    *(engine / name for name in ('wgpu_effect.cpp', 'wgpu_scene.cpp', 'wgpu_scene_playback.cpp',
                                                 'material_pipeline.cpp', 'texture_resource_manager.cpp',
                                                 'scene_renderer.cpp', 'hse_geometry.cpp', 'scene_motion.cpp',
                                                 'motion_presenter.cpp'))]
    inputs += dependencies
    captures = args.dialogue_canvases.resolve(strict=True) if args.dialogue_canvases else None
    if captures:
        inputs.append(captures)
    hashes = {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs}
    gs = (runtime / 'src/gs/gs.cpp').read_text()
    tables = gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
    (work / 'ct24_batch_inputs.inc').write_text(
        f'extern const char kHwShader[] = R"GS({(gpu / "hwdraw.wgsl").read_text()})GS";\n'
        f'const char kFixtureGsShader[] = R"GS({(gpu / "source_memory.wgsl").read_text()})GS";\n'
        'namespace ps2::gs {\nstd::uint8_t g_memory[kMemorySize]{};\n'
        + tables + scope(gs, 'void swizzle_tables(') + '\n}\n')
    binary = work / 'ct24-batch'
    command = [os.environ.get('CXX', 'g++'), '-std=c++20', '-DPS2_GPU', '-O1', '-ffp-contract=off',
               '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
               *['-I' + str(p) for p in (work, gpu, runtime / 'src', runtime / 'include',
                                         source / 'upstream/runtime/engine/include',
                                         source / 'native', source / 'tests/vendor/wgpu-native/include')],
               str(ROOT / 'tests/pc_scene_ct24_batch_wgpu.cpp'), *map(str, dependencies), str(library),
               '-Wl,-rpath,' + str(library.parent), '-o', str(binary)]
    report = {'scope': 'Synthetic offscreen production CT24 upload, exact dirty-region batching and native canvas readback; no game/window acceptance.',
              'wgpu_native': pin, 'sha256': hashes, 'cases': [], 'status': 'building', 'command': command}
    if captures:
        report['scope'] = ('Real edited-dialogue AOT canvas captures, production bridge/scene mapping and full shader on Vulkan; '
                           'controlled EVD/font/target, no GDI or gameplay visual acceptance.')
    receipt = work / ('dialogue-canvas-report.json' if captures else 'ct24-batch-report.json')
    try:
        subprocess.run(command, check=True, timeout=180)
        env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
        env.setdefault('XDG_RUNTIME_DIR', str(work))
        cases = ((1, 1280, 960, False), (1, 1280, 720, True),
                 (1, 1680, 720, True), (1, 1280, 800, True)) if captures else CASES
        for scale, width, height, wide in cases:
            command = [str(binary), str(scale), str(width), str(height), str(int(wide))]
            if captures:
                command.append(str(captures))
            proc = subprocess.run(command,
                                  env=env, text=True, capture_output=True, timeout=120)
            print(proc.stdout + proc.stderr, end='', flush=True)
            report['cases'].append({'scale': scale, 'width': width, 'height': height, 'wide': wide,
                                    'exit': proc.returncode, 'stdout': proc.stdout, 'stderr': proc.stderr})
            marker, count = ('PASS editable dialogue ', 6) if captures else ('PASS CT24 batch ', 10)
            sides = proc.stdout.count('PASS side balloon ')
            if (proc.returncode or proc.stdout.count(marker) != count or
                    (captures and (sides != 2 * wide or proc.stdout.count("PASS actor side balloon ") != 2 * wide)) or 'Validation Error' in proc.stderr):
                raise RuntimeError('Native canvas pixel/operation-count regression; see receipt')
        if any(hashlib.sha256(Path(path).read_bytes()).hexdigest() != digest for path, digest in hashes.items()):
            raise RuntimeError('A bound source changed during the GPU check; repeat against stable inputs')
        report['status'] = 'passed'
    except Exception as error:
        report.update(status='failed', error=str(error))
        raise
    finally:
        receipt.write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
