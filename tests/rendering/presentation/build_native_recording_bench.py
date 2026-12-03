#!/usr/bin/env python3
"""Build the retained-World CPU recording benchmark from revision-matched fixture objects.

First build run_native_motion_prefix_wgpu.py --optimize --build-only for the
selected source tree. This command reuses those supporting objects and builds
only the benchmark translation unit. The selected tree must contain the
native-pc-batching fixture. AT1_LINUX_VULKAN_ROOT identifies the same HAL SDK.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / 'tests/rendering/materials/native_pc_recording_bench.cpp'
WRAPS = ('at1HalEncoderBeginRenderPass', 'at1HalSubmit', 'at1HalDeviceCreateTexture',
         'at1HalEncoderCopyTextureToTexture', 'at1HalQueueWriteRgba8MipChain',
         'at1HalComputePassDispatchWorkgroups', 'at1HalRenderPassDrawWithState',
         'at1HalRenderPassDrawIndirectWithState', 'at1HalRenderPassDrawIndirectCountWithState',
         'at1HalDeviceCreateRenderPipeline')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-root', type=Path, default=ROOT)
    parser.add_argument('--objects', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--compiler', default=os.environ.get('CXX', 'clang++'))
    args = parser.parse_args()
    root = args.source_root.resolve(strict=True)
    objects = args.objects.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT']).resolve(strict=True)
    library = (sdk / 'lib/libat1_vulkan_hal.so').resolve(strict=True)
    runtime = root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    engine = root / 'upstream/runtime/engine'
    fixture = root / 'tests/rendering/presentation/native_motion_prefix_wgpu.cpp'
    flags = ['-std=c++20', '-O2', '-UNDEBUG', '-ffp-contract=off', '-DPS2_GPU',
             '-ffunction-sections', '-fdata-sections', '-pthread',
             '-DAT1_BENCH_FIXTURE="' + str(fixture) + '"',
             *['-I' + str(p) for p in (objects, gpu, runtime / 'src', runtime / 'include',
                                     root / 'native', root / 'tests', engine / 'include', sdk / 'include')]]
    obj = output / 'recording_bench.o'
    binary = output / 'recording-bench'
    subprocess.run([args.compiler, *flags, '-c', SOURCE, '-o', obj], check=True, timeout=300)
    names = ('at1_hd_textures', 'authored_painter', 'boundaries', 'hse_geometry', 'material_pipeline',
             'motion_presenter', 'scene_motion', 'scene_renderer', 'shaders', 'texture_resource_manager',
             'wgpu_effect', 'wgpu_scene', 'wgpu_scene_playback')
    support = [(objects / (name + '.o')).resolve(strict=True) for name in names]
    subprocess.run([args.compiler, obj, *support, '-Wl,--gc-sections',
                    *['-Wl,--wrap=' + name for name in WRAPS], '-pthread', library,
                    '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=90)
    sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    tracked = ('upstream/runtime/runtime/src/render/gpu/hwdraw.cpp',
               'upstream/runtime/runtime/src/render/gpu/hwdraw.wgsl',
               'upstream/runtime/runtime/src/render/gpu/native_parameter_arena.hpp',
               'tests/rendering/presentation/native_motion_prefix_wgpu.cpp',
               'tests/rendering/materials/native_pc_batching_pixels.inc')
    revision = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=root, text=True, capture_output=True)
    manifest = dict(head=revision.stdout.strip() if revision.returncode == 0 else None,
                    benchmark_sha256=sha(SOURCE), binary_sha256=sha(binary), library_sha256=sha(library),
                    source_hashes={p: sha(root / p) for p in tracked},
                    support_objects={p.name: sha(p) for p in support}, flags=flags)
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(binary, flush=True)


if __name__ == '__main__':
    main()
