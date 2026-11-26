#!/usr/bin/env python3
"""Opt-in small Windows/Vulkan native-ui compute/readback gate; no game/window.

Run via agent-storage. Reuses the installed compiler, WGPU DLL and swizzle slice
extractor; no SDK installation, copying or full runtime build.
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import subprocess

from gs_date24_native import COMPILER, WGPU, POWERSHELL, function, winpath

PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = PROJECT / 'upstream/runtime'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--red-control', action='store_true')
    args = parser.parse_args()
    obj, out = Path(os.environ['AGENT_OBJ_DIR']), Path(os.environ['AGENT_OUT_DIR'])
    shader = RUNTIME / 'runtime/src/gs/gpu/gs.wgsl'
    gs = RUNTIME / 'runtime/src/gs/gs.cpp'
    files = [shader, gs, PROJECT / 'native/at1_native_ui.hpp', PROJECT / 'native/at1_text_renderer.hpp',
             PROJECT / 'tests/native_ui_samples.hpp', PROJECT / 'tests/native_ui_wgpu.cpp',
             PROJECT / 'tests/gs_date24_native.py', Path(__file__),
             WGPU / 'lib/wgpu_native.dll', WGPU / 'include/webgpu/webgpu.h', WGPU / 'include/webgpu/wgpu.h']
    sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    binding = {str(p): sha(p) for p in files}
    report = {'scope': 'offscreen Windows Vulkan complete production gs.wgsl native_ui entry; no game/font/window/input acceptance',
              'inputs': binding, 'checks': [], 'status': 'building'}
    report_path = out / 'native-ui-wgpu.json'
    save = lambda: report_path.write_text(json.dumps(report, indent=2) + '\n')
    save()
    try:
        source = gs.read_text()
        memory = '#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\nalignas(64) std::uint8_t g_memory[kMemorySize];\n'
        start = source.index('std::uint32_t g_off32[')
        memory += source[start:source.index('void raise(std::uint32_t bit)', start)]
        for signature in ['void swizzle_tables(', 'std::uint32_t address32(']:
            memory += function(source, signature)
        (obj / 'native_ui_memory.inc').write_text(memory + '}\n')
        binary = obj / 'native-ui-wgpu.exe'
        command = [str(COMPILER), '-std=c++20', '-O1', '-ffp-contract=off', '-ffunction-sections',
                   '-fdata-sections', '-Wl,--gc-sections', '-static-libgcc', '-static-libstdc++',
                   '-I' + winpath(RUNTIME / 'runtime/src'), '-I' + winpath(RUNTIME / 'runtime/include'),
                   '-I' + winpath(PROJECT / 'native'),
                   '-I' + winpath(WGPU / 'include'), '-I' + winpath(obj),
                   winpath(PROJECT / 'tests/native_ui_wgpu.cpp'),
                   winpath(WGPU / 'lib/libwgpu_native.dll.a'), '-o', winpath(binary)]
        env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
        env.update(TEMP=winpath(obj), TMP=winpath(obj))
        env['WSLENV'] = ':'.join([k for k in env.get('WSLENV', '').split(':')
                                  if k.split('/')[0] not in {'TEMP', 'TMP'}] + ['TEMP', 'TMP'])
        compiled = subprocess.run(command, env=env, capture_output=True, text=True, timeout=180)
        report['compile'] = {'exit': compiled.returncode, 'output': (compiled.stdout + compiled.stderr)[-8000:]}
        save()
        if compiled.returncode:
            raise RuntimeError('native fixture compile failed: ' + report['compile']['output'])
        targets = [('production', shader, range(1, 7), 0)]
        if args.red_control:
            # The old shader repeats one logical source pixel across all samples.
            baseline = shader.read_text()
            old = '    let src = native_ui_source(pixel, k);'
            if baseline.count(old) != 1:
                raise RuntimeError('nonunique RED control boundary')
            red = obj / 'native-ui-old-repeat.wgsl'
            red.write_text(baseline.replace(old, '    let src = data[prm(6u) + pixel];', 1))
            # Also prove that arbitrary nearest picking loses dense coverage.
            nearest = obj / 'native-ui-nearest-reduction.wgsl'
            nearest.write_text(baseline.replace('if (SCALE >= density) {', 'if (true) {', 1))
            targets += [('private_old_repeat', red, [4], 1), ('private_nearest_reduction', nearest, [1, 3], 1)]
        quote = lambda s: "'" + str(s).replace("'", "''") + "'"
        for label, path, scales, expected in targets:
            for scale in scales:
                # Child-only DLL search path: shared SDK is not copied or changed.
                script = "$ErrorActionPreference='Stop'; $env:PATH=" + quote(winpath(WGPU / 'lib')) + "+';'+$env:PATH; & "
                script += ' '.join(map(quote, [winpath(binary), winpath(path), scale])) + '; exit $LASTEXITCODE'
                proc = subprocess.run([POWERSHELL, '-NoProfile', '-NonInteractive', '-Command', script],
                                      env=env, capture_output=True, text=True, timeout=180)
                output = proc.stdout + proc.stderr
                report['checks'].append({'label': label, 'scale': scale, 'exit': proc.returncode,
                                         'expected_exit': expected, 'output': output[-8000:]})
                report['inputs_unchanged'] = all(sha(Path(p)) == h for p, h in binding.items())
                save()
                print(label, scale, proc.returncode, output)
                marker = f'PRODUCTION_WGSL_NATIVE_UI scale={scale} cases=180 '
                if proc.returncode != expected or marker not in output or 'api_errors=0' not in output:
                    raise RuntimeError('native WGPU gate failed (see native-ui-wgpu.json)')
                if expected == 0 and marker + 'mismatches=0' not in output:
                    raise RuntimeError('production pixels differ from the independent oracle')
                if scale == 1 and 'PASS CT24 upload arena+cache:' not in output:
                    raise RuntimeError('CT24 direct color upload was not checked')
                if not report['inputs_unchanged']:
                    raise RuntimeError('inputs changed during acceptance')
        report['status'] = 'passed'
    except Exception as error:
        report.update(status='failed', error=str(error))
        raise
    finally:
        save()


if __name__ == '__main__':
    main()
