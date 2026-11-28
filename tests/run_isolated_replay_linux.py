#!/usr/bin/env python3
"""Offscreen isolated GS replay gate, not gameplay or animation acceptance.
Requires a C++20 compiler, Linux Python wgpu package and Vulkan/OpenGL adapter.
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import shlex
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def scope(source, signature):
    start = source.index(signature)
    opening = source.index('{', start)
    depth = 1
    for end in range(opening + 1, len(source)):
        depth += (source[end] == '{') - (source[end] == '}')
        if not depth:
            return source[start:end + 1]
    raise ValueError('unterminated production function')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--backend', choices=['vulkan', 'opengl'], default='opengl')
    args = parser.parse_args()
    obj = args.work_dir.resolve()
    obj.mkdir(parents=True, exist_ok=True)
    report = {'scope': 'isolated command replay, production raster sprite midpoint and native_ui; NOT gameplay animation acceptance', 'status': 'failed'}
    try:
        import wgpu
        resources = Path(wgpu.__file__).resolve().parent / 'resources'
        runtime = ROOT / 'upstream/runtime/runtime'
        gs = runtime / 'src/gs/gs.cpp'
        shader = runtime / 'src/gs/gpu/gs.wgsl'
        helper = runtime / 'src/gs/gpu/isolated_replay.hpp'
        test = ROOT / 'tests/isolated_replay_wgpu.cpp'
        library = resources / 'libwgpu_native-release.so'
        sources = [gs, shader, helper, helper.parent/'sprite_translation.hpp', ROOT/'native/at1_scene_provenance.hpp', test, Path(__file__), library, resources/'webgpu.h', resources/'wgpu.h']
        digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
        report['inputs'] = {str(p): digest(p) for p in sources}
        source = gs.read_text()
        start = source.index('std::uint32_t g_off32[')
        memory = '#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\nalignas(64) std::uint8_t g_memory[kMemorySize];\n'
        memory += source[start:source.index('void raise(std::uint32_t bit)', start)]
        for signature in ('void swizzle_tables(', 'std::uint32_t address32('):
            memory += scope(source, signature) + '\n'
        (obj/'native_ui_memory.inc').write_text(memory+'}\n')
        include = obj/'include/webgpu'
        include.mkdir(parents=True, exist_ok=True)
        for name in ('webgpu.h', 'wgpu.h'):
            shutil.copyfile(resources/name, include/name)
        binary = obj/'isolated-replay'
        command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-misleading-indentation', *['-I'+str(p) for p in (runtime/'include', ROOT/'native', runtime/'src', helper.parent, obj, include.parent)], str(test), str(library), '-Wl,-rpath,'+str(resources), '-o', str(binary)]
        build = subprocess.run(command, text=True, capture_output=True, timeout=120)
        report['compile'] = {'exit': build.returncode, 'output': build.stdout+build.stderr}
        if build.returncode:
            raise RuntimeError(report['compile']['output'])
        run = subprocess.run([str(binary), str(shader), '1', args.backend], text=True, capture_output=True, timeout=120)
        report.update(backend=args.backend, wgpu_version=wgpu.__version__, exit=run.returncode, output=run.stdout+run.stderr)
        print(report['output'])
        report['inputs_unchanged'] = all(digest(Path(p)) == h for p,h in report['inputs'].items())
        if run.returncode or 'PASS owned six-buffer reset' not in report['output'] or not report['inputs_unchanged']:
            raise RuntimeError('isolated replay acceptance failed')
        report['status'] = 'passed'
    finally:
        (obj/'isolated-replay.json').write_text(json.dumps(report, indent=2)+'\n')


if __name__ == '__main__':
    main()
