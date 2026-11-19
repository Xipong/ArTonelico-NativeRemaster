#!/usr/bin/env python3
"""Run the complete production native-UI WGSL offscreen on Linux.

Optional test dependencies: a C++20 compiler, the Python ``wgpu`` package and a
working Vulkan or OpenGL adapter (including Mesa llvmpipe). These are not runtime
game dependencies. No window, game data, input injection or SDK installation.
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import shlex
import shutil
import subprocess

from test_gpu_present_ack import scope

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--backend', choices=('auto', 'vulkan', 'opengl'), default='auto')
    parser.add_argument('--red-control', action='store_true')
    parser.add_argument('--direct-high', action='store_true', help='direct high glyph coverage, no intermediate density grid')
    parser.add_argument('--high-density', action='store_true', help='96px glyph atlas source detail; optionally combine with --legacy-wide-metadata')
    fixtures = parser.add_mutually_exclusive_group()
    fixtures.add_argument('--legacy-wide-metadata', '--affine', dest='affine', action='store_true',
                          help='verify canonical source coverage with ignored legacy wide_pc metadata')
    fixtures.add_argument('--prompt-canvases', type=Path, help='30 production-hook canvas fixtures from native_prompt_canvas_cpu')
    fixtures.add_argument('--caption-canvases', type=Path, help='52 density-4 retail producer/DMA captions, pixel oracle relocated to (10,20)')
    args = parser.parse_args()
    if args.direct_high: args.high_density=True
    if (args.prompt_canvases or args.caption_canvases) and args.red_control:
        parser.error('captured canvas readback is separate from the full ABI negative controls')
    obj = args.work_dir.resolve() / 'obj'
    obj.mkdir(parents=True, exist_ok=True)
    report_path = obj.parent / 'native-ui-wgpu-linux.json'
    report = {'scope': 'complete production WGSL native_ui compute/readback; no game or font acceptance',
              'status': 'building', 'checks': []}
    if args.high_density and (args.prompt_canvases or args.caption_canvases): parser.error('high-density needs synthetic glyph fixtures')
    if args.high_density: report['glyph_tile_side']=96
    if args.affine:
        report.update(scope='canonical source atlas production WGSL with ignored legacy wide_pc metadata; independent lattice oracle; no live game acceptance')
    if args.caption_canvases:
        report.update(scope='complete production WGSL readback of 52 retail producer/DMA caption canvases; no gameplay or Windows acceptance',
                      fixture_rows=26, scratchpad_banks=2, fixture_density=4,
                      test_only_position_normalization=[10, 20])
    save = lambda: report_path.write_text(json.dumps(report, indent=2) + '\n')
    save()
    try:
        import wgpu
        resources = Path(wgpu.__file__).resolve().parent / 'resources'
        library = resources / 'libwgpu_native-release.so'
        if not library.is_file():
            raise RuntimeError('the Linux wgpu Python package must provide libwgpu_native-release.so')
        backend = args.backend
        if backend == 'auto':
            adapter = wgpu.gpu.request_adapter_sync(power_preference='low-power')
            backend = {'Vulkan': 'vulkan', 'OpenGL': 'opengl'}.get(adapter.info['backend_type'])
            if backend is None:
                raise RuntimeError('this gate requires a Vulkan or OpenGL adapter')
            report['adapter'] = dict(adapter.info)
        report.update(backend=backend, wgpu_version=wgpu.__version__)
        shader = RUNTIME / 'src/gs/gpu/gs.wgsl'
        gs = RUNTIME / 'src/gs/gs.cpp'
        sources = [shader, gs, RUNTIME / 'src/gs/gs.hpp',
                   RUNTIME / 'include/ps2/cpu.hpp', RUNTIME / 'include/ps2/system.hpp',
                   ROOT / 'native/at1_native_ui.hpp', ROOT / 'tests/native_ui_samples.hpp',
                   ROOT / 'tests/native_ui_wgpu.cpp', ROOT / 'tests/test_gpu_present_ack.py', Path(__file__),
                   resources / 'webgpu.h', resources / 'wgpu.h', library]
        sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
        if args.prompt_canvases or args.caption_canvases:
            sources.append((args.prompt_canvases or args.caption_canvases).resolve())
        binding = {str(p): sha(p) for p in sources}
        report['inputs'] = binding
        # Keep the production swizzle tables and address32 implementation, just
        # as the Windows fixture does, without linking unrelated emulator code.
        source = gs.read_text()
        start = source.index('std::uint32_t g_off32[')
        memory = '#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\nalignas(64) std::uint8_t g_memory[kMemorySize];\n'
        memory += source[start:source.index('void raise(std::uint32_t bit)', start)]
        for signature in ('void swizzle_tables(', 'std::uint32_t address32('):
            memory += scope(source, signature) + '\n'
        (obj / 'native_ui_memory.inc').write_text(memory + '}\n')
        include = obj / 'include/webgpu'
        include.mkdir(parents=True, exist_ok=True)
        for name in ('webgpu.h', 'wgpu.h'):
            shutil.copyfile(resources / name, include / name)
        binary = obj / 'native-ui-wgpu'
        command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1',
                   '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'tests'),
                   '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME / 'src'),
                   '-I' + str(obj), '-I' + str(include.parent),
                   str(ROOT / 'tests/native_ui_wgpu.cpp'), str(library),
                   '-Wl,-rpath,' + str(resources), '-o', str(binary)]
        build = subprocess.run(command, text=True, capture_output=True, timeout=120)
        report['compile'] = {'command': command, 'exit': build.returncode,
                             'output': (build.stdout + build.stderr)[-8000:]}
        save()
        if build.returncode:
            raise RuntimeError('offscreen fixture compile failed: ' + report['compile']['output'])
        targets = [('production', shader, range(1, 7), 0)]
        if args.red_control:
            baseline = shader.read_text()
            mutations = (
                ('wrong_glyph_alpha', 'alpha = max(alpha,a);', 'alpha = 0u;', [2]),
                ('rounded_glyph_pen', 'let origin = vec2<u32>(data[q], data[q+1u]) * density;',
                 'let origin = (vec2<u32>(data[q], data[q+1u]) / 24u) * 24u * density;', [3]),
                ('wrong_source', '    let src = native_ui_source(pixel, k);',
                 '    let src = data[prm(6u) + pixel];', [4]),
                ('nearest_fractional_scaling', 'if (SCALE % density == 0u) {', 'if (true) {', [1, 3, 5, 6]),
                ('wrong_stream_index', '    let logical = native_ui_stream_pixel(pixel);',
                 '    let logical = pixel;', [4]),
            )
            if args.affine:
                mutations = (('shifted_canonical_origin', '    let x = prm(2u) + logical % width;',
                              '    let x = (320u + 3u * prm(2u)) / 4u + logical % width;', [2]),)
            if args.high_density:
                mutations=(('wrong_high_tile_size','let side = select(24u, 96u, high);','let side = 24u;',[4]),)
            if args.direct_high:
                mutations=(('wrong_source_cell_size','let cell=7*scale;','let cell=8*scale;',[3]),)
            for name, before, after, scales in mutations:
                if baseline.count(before) != 1:
                    raise RuntimeError('nonunique negative-control boundary: ' + name)
                path = obj / (name + '.wgsl')
                path.write_text(baseline.replace(before, after, 1))
                targets.append((name, path, scales, 1))
        for label, path, scales, expected in targets:
            for scale in scales:
                environment = dict(os.environ)
                if args.direct_high: environment['AT1_DIRECT_UI']='1'
                else: environment.pop('AT1_DIRECT_UI',None)
                if args.high_density: environment['AT1_HIGH_UI']='1'
                else: environment.pop('AT1_HIGH_UI',None)
                if args.affine: environment['AT1_AFFINE_UI']='1'
                else: environment.pop('AT1_AFFINE_UI',None)
                if args.prompt_canvases:
                    environment['AT1_PROMPT_CANVASES'] = str(args.prompt_canvases.resolve())
                else:
                    environment.pop('AT1_PROMPT_CANVASES', None)
                if args.caption_canvases:
                    environment['AT1_CAPTION_CANVASES'] = str(args.caption_canvases.resolve())
                else:
                    environment.pop('AT1_CAPTION_CANVASES', None)
                proc = subprocess.run([str(binary), str(path), str(scale), backend],
                                      text=True, capture_output=True, timeout=120, env=environment)
                output = proc.stdout + proc.stderr
                report['checks'].append({'label': label, 'scale': scale, 'exit': proc.returncode,
                                         'expected_exit': expected, 'output': output[-8000:]})
                report['inputs_unchanged'] = all(sha(Path(p)) == h for p, h in binding.items())
                save()
                print(label, scale, proc.returncode, output, flush=True)
                cases = 60 if (args.affine or args.high_density) else 416 if args.caption_canvases else 240 if args.prompt_canvases else 180
                marker = f'PRODUCTION_WGSL_NATIVE_UI scale={scale} cases={cases} '
                if proc.returncode != expected or marker not in output or 'api_errors=0' not in output:
                    raise RuntimeError('offscreen production shader gate failed')
                if expected == 0 and marker + 'mismatches=0' not in output:
                    raise RuntimeError('native UI pixels differ from the independent oracle')
                if not report['inputs_unchanged']:
                    raise RuntimeError('source inputs changed during acceptance')
        report['status'] = 'passed'
    except Exception as error:
        report.update(status='failed', error=str(error))
        raise
    finally:
        save()
        print('Report:', report_path)


if __name__ == '__main__':
    main()
