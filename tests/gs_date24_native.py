"""Opt-in Windows/Vulkan console gate; complete gs.wgsl -> raster -> VRAM readback.

Run via agent-storage; shared SDKs only, no game/window/audio/input or SDK copies.
Example: scripts/agent-storage run --task at-date24-gpu --keep out/gs-date24-gpu.json --
  scripts/agent-python -B projects/ArTonelicoNative/tests/gs_date24_native.py --red-control
The mandatory CPU regression is test_gs_date24.py. This gate needs Windows Vulkan.
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import subprocess

WORK = Path('/home/xipong/agent-work-main')
PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', WORK / 'builds/ArTonelicoNative/private/runtime-desktop-v2'))
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', WORK / 'toolchains/ps2-native-deps/windows-x64/wgpu-native'))
COMPILER = Path(os.environ.get('AT1_WINDOWS_CXX', WORK / 'toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'))
POWERSHELL = '/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def winpath(path):
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip().replace('\\', '/')


def function(source, signature):
    """Verbatim complete host setup functions, not a translated shader/predicate."""
    start = source.index(signature)
    brace = source.index('{', start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end] + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--red-control', action='store_true', help='also test private shader copy without DATE24 guard')
    args = parser.parse_args()
    obj, out = Path(os.environ['AGENT_OBJ_DIR']), Path(os.environ['AGENT_OUT_DIR'])
    binary = obj / 'gs-date24-wgpu.exe'
    source = RUNTIME / 'runtime/src/gs/gpu/gpu.cpp'
    shader = RUNTIME / 'runtime/src/gs/gpu/gs.wgsl'
    files = [source, shader, RUNTIME / 'runtime/src/gs/gs.cpp',
             PROJECT / 'tests/gs_date24_cases.hpp', PROJECT / 'tests/gs_date24_wgpu.cpp', Path(__file__),
             WGPU / 'lib/wgpu_native.dll', WGPU / 'include/webgpu/webgpu.h', WGPU / 'include/webgpu/wgpu.h']
    binding = {str(p): sha(p) for p in files}
    body = source.read_text()
    setup = '#include "gs/gs.hpp"\nnamespace date24_setup {\nusing namespace ps2::gs;\nunsigned g_clut_slot = 0;\n'
    for signature in ['std::uint32_t z_max(', 'void fmt_words(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t *out) {',
                      'std::uint32_t make_setup(const State &st, std::uint64_t attr, std::uint32_t *w) {']:
        setup += function(body, signature)
    (obj / 'gs_date24_setup.inc').write_text(setup + '}\n')
    memory_source = (RUNTIME / 'runtime/src/gs/gs.cpp').read_text()
    memory = '#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\nalignas(64) std::uint8_t g_memory[kMemorySize];\n'
    start = memory_source.index('std::uint32_t g_off32[')
    memory += memory_source[start:memory_source.index('void raise(std::uint32_t bit)', start)]
    for signature in ['std::uint8_t *memory()', 'void swizzle_tables(', 'std::uint32_t read_pixel(', 'void write_pixel(']:
        memory += function(memory_source, signature)
    (obj / 'gs_date24_memory.inc').write_text(memory + '}\n')
    result = {'scope': 'Windows Vulkan offscreen complete production WGSL raster; no game/window/input/audio',
              'source_sha256': binding, 'checks': [], 'status': 'building',
              'host_setup': 'verbatim production z_max/fmt_words/make_setup slice',
              'memory_oracle': 'verbatim production gs.cpp swizzle tables/build/read/write leaf',
              'shader': 'entire production gs.wgsl, unchanged for green; HAS_HD=0 HAS_MIP=0 TILE=16'}
    (out / 'gs-date24-gpu.json').write_text(json.dumps(result, indent=2) + '\n')
    command = [str(COMPILER), '-std=c++20', '-O1', '-ffp-contract=off', '-ffunction-sections',
               '-fdata-sections', '-Wl,--gc-sections', '-static-libgcc', '-static-libstdc++',
               '-I'+winpath(RUNTIME / 'runtime/src'), '-I'+winpath(RUNTIME / 'runtime/include'),
               '-I'+winpath(PROJECT / 'native'),
               '-I'+winpath(WGPU / 'include'), '-I'+winpath(obj),
               winpath(PROJECT / 'tests/gs_date24_wgpu.cpp'),
               winpath(WGPU / 'lib/libwgpu_native.dll.a'), '-o', winpath(binary)]
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    env.update(TEMP=winpath(obj), TMP=winpath(obj))
    env['WSLENV'] = ':'.join([k for k in env.get('WSLENV', '').split(':') if k.split('/')[0] not in {'TEMP', 'TMP'}] + ['TEMP', 'TMP'])
    compiled = subprocess.run(command, env=env, capture_output=True, text=True, timeout=180)
    if compiled.returncode:
        result.update(status='compile_failed', compile_output=(compiled.stdout + compiled.stderr)[-8000:])
        (out / 'gs-date24-gpu.json').write_text(json.dumps(result, indent=2) + '\n')
        raise RuntimeError('native fixture compile failed:\n' + compiled.stdout + compiled.stderr)
    targets = [('production', shader, 0)]
    if args.red_control:
        guard = '        if ((s.fpsm & 0xFu) == PSMCT24) { return; }\n'
        baseline = shader.read_text()
        if baseline.count(guard) != 1:
            raise RuntimeError('cannot uniquely remove DATE24 guard for private RED control')
        red = obj / 'date24-before.wgsl'
        red.write_text(baseline.replace(guard, '', 1))
        targets.insert(0, ('private_without_date24_guard', red, 1))
    def quote(s):
        return "'" + s.replace("'", "''") + "'"
    for label, path, expected in targets:
        for scale in [1, 4]:
            # Per-child PATH only: use the existing shared DLL, never copy the SDK.
            script = "$ErrorActionPreference='Stop'; $env:PATH=" + quote(winpath(WGPU / 'lib')) + "+';'+$env:PATH; & "
            script += ' '.join(map(quote, [winpath(binary), winpath(path), str(scale)])) + '; exit $LASTEXITCODE'
            proc = subprocess.run([POWERSHELL, '-NoProfile', '-NonInteractive', '-Command', script],
                                  env=env, capture_output=True, text=True, timeout=180)
            text = proc.stdout + proc.stderr
            row = {'label': label, 'scale': scale, 'shader_sha256': sha(path), 'exit': proc.returncode,
                   'expected_exit': expected, 'output': text[-8000:]}
            result['checks'].append(row)
            result['inputs_unchanged'] = all(sha(Path(p)) == h for p, h in binding.items())
            (out / 'gs-date24-gpu.json').write_text(json.dumps(result, indent=2) + '\n')
            print(label, 'scale', scale, 'exit', proc.returncode, '\n' + text)
            marker = f'PRODUCTION_WGSL_DATE scale={scale} cases=1040 mismatches={80 if expected else 0} api_errors=0'
            if proc.returncode != expected or marker not in text or not result['inputs_unchanged']:
                raise RuntimeError('native WGPU gate failed (see gs-date24-gpu.json)')
    result['status'] = 'passed'
    (out / 'gs-date24-gpu.json').write_text(json.dumps(result, indent=2) + '\n')


if __name__ == '__main__':
    main()
