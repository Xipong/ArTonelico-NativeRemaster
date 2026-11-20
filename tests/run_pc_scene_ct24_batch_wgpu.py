#!/usr/bin/env python3
"""Check ordered CT24 upload batching through the production offscreen renderer.

Runs complete gs.wgsl upload/canvas shaders and hwdraw.cpp, using synthetic RGB
and an independently patterned native attachment. No retail assets or window.
Missing Vulkan/WGPU or mismatched SDK versions are failures, never skipped.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

import wgpu
from wgpu.backends.wgpu_native._ffi import lib_version_info

from test_pc_scene_sprite_owner import scope

ROOT = Path(__file__).resolve().parents[1]
CASES = ((1, 640, 448, False), (2, 1365, 767, False), (3, 1365, 767, True))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--source-root', type=Path, default=ROOT,
                        help='Production checkout to test; fixtures remain from this checkout.')
    args = parser.parse_args()
    source = args.source_root.resolve()
    runtime = source / 'upstream/runtime/runtime'
    gpu = runtime / 'src/gs/gpu'
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    pin = json.loads((source / 'tests/vendor/wgpu-native/manifest.json').read_text())['wgpu_native']['tag'].removeprefix('v')
    if '.'.join(map(str, lib_version_info)) != pin:
        raise RuntimeError(f'WGPU SDK mismatch: {lib_version_info} != {pin}')
    inputs = [gpu / name for name in ('hwdraw.cpp', 'hwdraw.hpp', 'hwdraw.wgsl', 'gs.wgsl')]
    inputs += [runtime / 'src/gs/gs.cpp', ROOT / 'tests/pc_scene_ct24_batch_wgpu.cpp', Path(__file__)]
    hashes = {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs}
    gs = (runtime / 'src/gs/gs.cpp').read_text()
    tables = gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
    (work / 'ct24_batch_inputs.inc').write_text(
        f'extern const char kHwShader[] = R"GS({(gpu / "hwdraw.wgsl").read_text()})GS";\n'
        f'const char kFixtureGsShader[] = R"GS({(gpu / "gs.wgsl").read_text()})GS";\n'
        'namespace ps2::gs {\nstd::uint8_t g_memory[kMemorySize]{};\n'
        + tables + scope(gs, 'void swizzle_tables(') + '\n}\n')
    library = Path(wgpu.__file__).parent / 'resources/libwgpu_native-release.so'
    if not library.is_file():
        raise RuntimeError(f'Missing Linux WGPU library: {library}')
    binary = work / 'ct24-batch'
    command = [os.environ.get('CXX', 'g++'), '-std=c++20', '-DPS2_GPU', '-O1', '-ffp-contract=off',
               '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-pthread',
               *['-I' + str(p) for p in (work, gpu, runtime / 'src', runtime / 'include',
                                         source / 'native', source / 'tests/vendor/wgpu-native/include')],
               str(ROOT / 'tests/pc_scene_ct24_batch_wgpu.cpp'), str(library),
               '-Wl,-rpath,' + str(library.parent), '-o', str(binary)]
    report = {'scope': 'Synthetic offscreen production CT24 upload, exact dirty-region batching and native canvas readback; no game/window acceptance.',
              'wgpu_native': pin, 'sha256': hashes, 'cases': [], 'status': 'building', 'command': command}
    receipt = work / 'ct24-batch-report.json'
    try:
        subprocess.run(command, check=True, timeout=180)
        env = {key: value for key, value in os.environ.items() if not key.startswith('PS2_')}
        env.setdefault('XDG_RUNTIME_DIR', str(work))
        for scale, width, height, wide in CASES:
            proc = subprocess.run([str(binary), str(scale), str(width), str(height), str(int(wide))],
                                  env=env, text=True, capture_output=True, timeout=120)
            print(proc.stdout + proc.stderr, end='', flush=True)
            report['cases'].append({'scale': scale, 'width': width, 'height': height, 'wide': wide,
                                    'exit': proc.returncode, 'stdout': proc.stdout, 'stderr': proc.stderr})
            if proc.returncode or proc.stdout.count('PASS CT24 batch ') != 10 or 'Validation Error' in proc.stderr:
                raise RuntimeError('CT24 batch pixel/operation-count regression; see receipt')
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
