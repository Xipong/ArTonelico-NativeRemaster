#!/usr/bin/env python3
"""Build the retained-World CPU recording benchmark from revision-matched fixture objects.

First build run_native_motion_prefix_vulkan.py --optimize --build-only for the
selected source tree. This command reuses those supporting objects and builds
only the benchmark translation unit. Use the same fixture root for both sides
of an A/B comparison. AT1_LINUX_VULKAN_ROOT identifies the matching Vulkan SDK.
"""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-root', type=Path, default=ROOT, help='production sources used for this binary')
    parser.add_argument('--fixture-root', type=Path, default=ROOT, help='checkout providing shared benchmark inputs and observers')
    parser.add_argument('--objects', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--compiler', default=os.environ.get('CXX', 'clang++'))
    args = parser.parse_args()
    root = args.source_root.resolve(strict=True)
    fixture_root = args.fixture_root.resolve(strict=True)
    source = fixture_root / 'tests/rendering/materials/native_pc_recording_bench.cpp'
    objects = args.objects.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT']).resolve(strict=True)
    library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    runtime = root / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    engine = root / 'upstream/runtime/engine'
    fixture = fixture_root / 'tests/rendering/presentation/native_motion_prefix_vulkan.cpp'
    flags = ['-std=c++20', '-O2', '-UNDEBUG', '-ffp-contract=off',
             '-ffunction-sections', '-fdata-sections', '-pthread',
             '-DAT1_BENCH_FIXTURE="' + str(fixture) + '"',
             *['-I' + str(p) for p in (objects, gpu, runtime / 'src', runtime / 'include',
                                     root / 'native', fixture_root / 'tests', engine / 'include', sdk / 'include')]]
    obj = output / 'recording_bench.o'
    binary = output / 'recording-bench'
    subprocess.run([args.compiler, *flags, '-c', source, '-o', obj], check=True, timeout=300)
    # The fixture owns its call observers. Derive link wrapping from the actual
    # object so its observer set stays exact for the selected source revision.
    undefined = subprocess.check_output(['nm', '-u', obj], text=True)
    observers = sorted(set(re.findall(r'\b__real_(at1Vk\w+)\b', undefined)))
    names = ('at1_hd_textures', 'authored_painter', 'boundaries', 'hse_geometry', 'material_pipeline',
             'visual_scene', 'scene_renderer', 'texture_resource_manager',
             'vulkan_effect', 'vulkan_scene', 'hwdraw',
             *(p.stem for p in sorted((root / 'upstream/runtime/runtime/src/render/gpu/scene').glob('*.cpp'))))
    support = [(objects / (name + '.o')).resolve(strict=True) for name in names]
    subprocess.run([args.compiler, obj, *support, '-Wl,--gc-sections',
                    *['-Wl,--wrap=' + name for name in observers], '-pthread', library,
                    '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=90)
    # The linked Vulkan SDK owns the offline programs. Verify its source
    # receipt and exact loaded library instead of searching C++ for source text.
    sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    receipt = json.loads((sdk / 'build-receipt.json').read_text())
    shader_root = root / 'upstream/runtime/engine/vulkan'
    crate_sources = {p.relative_to(root).as_posix(): sha(p)
                     for p in sorted(shader_root.rglob('*')) if p.is_file()
                     and 'target' not in p.relative_to(root).parts}
    if receipt['sources'] != crate_sources or receipt['fixture_libraries'].get(library.name) != sha(library):
        raise ValueError(f'{library} does not match the selected shader checkout {root}')
    tracked = ('upstream/runtime/runtime/src/render/gpu/hwdraw.cpp',
               *(p.relative_to(root).as_posix() for p in sorted(
                   (root / 'upstream/runtime/runtime/src/render/gpu/scene').glob('*')) if p.is_file()),
               'upstream/runtime/runtime/src/render/gpu/native_parameter_arena.hpp',
               'upstream/runtime/runtime/include/at1_visual_state.hpp',
               'upstream/runtime/runtime/include/at1_hip_game_pose.hpp',
               *crate_sources)
    fixtures = (fixture, source, source.with_name('native_pc_batching_pixels.inc'),
                source.with_name('native_pc_materials_pixels.inc'), fixture_root / 'tests/native_scene_consumer_vulkan.cpp')
    revision = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=root, text=True, capture_output=True)
    manifest = dict(head=revision.stdout.strip() if revision.returncode == 0 else None,
                    benchmark_sha256=sha(source), fixture_sha256={p.relative_to(fixture_root).as_posix(): sha(p) for p in fixtures},
                    binary_sha256=sha(binary), library_sha256=sha(library),
                    source_hashes={p: sha(root / p) for p in tracked},
                    support_objects={p.name: sha(p) for p in support}, native_observers=observers, flags=flags)
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(binary, flush=True)


if __name__ == '__main__':
    main()
