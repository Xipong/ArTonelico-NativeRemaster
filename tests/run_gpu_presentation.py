#!/usr/bin/env python3
"""No game: execute exact GPU ownership code with controlled native outcomes; Windows TU syntax."""
from pathlib import Path
import hashlib
import json
import os
import re
import subprocess
import sys

P = Path(__file__).resolve().parents[1]
R = P / 'upstream/runtime'
WS = Path('/home/xipong/agent-work-main')

def functions(source, names):
    result = []
    for name in names:
        match = re.search(r'^(?:void|bool) ' + name + r'\([^\n]*\) \{', source, re.M)
        if not match:
            raise RuntimeError('missing production function: ' + name)
        opening = match.end() - 1
        depth = 0
        for token in re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\x27(?:\\.|[^\x27\\])*\x27|[{}]', source[opening:], re.S):
            if token[0] == '{':
                depth += 1
            elif token[0] == '}':
                depth -= 1
                if not depth:
                    result.append(source[match.start():opening + token.end()])
                    break
        else:
            raise RuntimeError('unclosed production function: ' + name)
    return '\n\n'.join(result) + '\n'

def win(path):
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()

def main():
    out = Path(os.environ['AGENT_OUT_DIR'])
    gpu = R / 'runtime/src/gs/gpu/gpu.cpp'
    source = gpu.read_text()
    # Bind the selected owner, not unrelated concurrently changing HD/draw/menu code.
    state = source.split('// Pixels live in the two display-field regions', 1)[1].split('\nenum Pipeline', 1)[0]
    selected = '// Pixels live in the two display-field regions' + state + functions(source, [
        'present', 'suspend_presentation', 'reset_presentation', 'set_scheduled_presentation',
        'scheduled_picture_available', 'present_again'])
    (out / 'gpu_presentation_slice.hpp').write_text(selected)
    fixture = P / 'tests/gpu_presentation_cpu.cpp'
    report = {'scope': 'exact production GPU ownership/deadline code; controlled WGPU/submit boundary, NOT actual GPU/game execution',
              'source_sha256': hashlib.sha256(selected.encode()).hexdigest(), 'status': 'started'}
    try:
        exe = out / 'gpu-presentation'
        command = ['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread', '-I' + str(out),
                   '-I' + str(R / 'host'), '-I' + str(R / 'runtime/include'), str(fixture), '-o', str(exe)]
        for name, args in [('compile', command), ('execute', [str(exe)])]:
            result = subprocess.run(args, text=True, capture_output=True, timeout=120)
            (out / (name + '.txt')).write_text(result.stdout + result.stderr)
            if result.returncode:
                raise RuntimeError(name + ': ' + result.stdout + result.stderr)
            if name == 'execute':
                report['checks'] = json.loads(result.stdout)
        compiler = WS / 'toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
        sdk = WS / 'toolchains/ps2-native-deps/windows-x64/wgpu-native'
        env = os.environ.copy()
        env['TEMP'] = env['TMP'] = win(Path(os.environ['AGENT_RUN_DIR']))
        env['WSLENV'] = ':'.join([s for s in env.get('WSLENV', '').split(':') if s and s.split('/')[0] not in ('TEMP', 'TMP')] + ['TEMP', 'TMP'])
        windows_fixture = out / 'gpu-presentation.exe'
        fixture_args = [str(compiler), '-std=c++20', '-O2', '-static', '-Wall', '-Wextra', '-Werror',
                        '-I' + win(out), '-I' + win(R / 'host'), '-I' + win(R / 'runtime/include'),
                        win(fixture), '-o', win(windows_fixture)]
        result = subprocess.run(fixture_args, env=env, capture_output=True, text=True, timeout=240)
        if result.returncode:
            raise RuntimeError('Windows ownership fixture compile: ' + result.stdout + result.stderr)
        windows_fixture.chmod(0o755)
        result = subprocess.run([str(windows_fixture)], env=env, capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise RuntimeError('Windows ownership fixture: ' + result.stdout + result.stderr)
        report['windows_checks'] = json.loads(result.stdout)
        args = [str(compiler), '-std=c++20', '-DPS2_GPU', '-fsyntax-only',
                '-I' + win(P / 'native'), '-I' + win(R / 'runtime/include'), '-I' + win(sdk / 'include'), win(gpu)]
        result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=240)
        (out / 'gpu-windows-syntax.txt').write_text(result.stdout + result.stderr)
        if result.returncode:
            raise RuntimeError('Windows gpu.cpp syntax: ' + result.stdout + result.stderr)
        report['windows_gpu_syntax'] = 'passed'
        current = gpu.read_text()
        rebound = '// Pixels live in the two display-field regions' + current.split('// Pixels live in the two display-field regions', 1)[1].split('\nenum Pipeline', 1)[0] + functions(current, [
            'present', 'suspend_presentation', 'reset_presentation', 'set_scheduled_presentation', 'scheduled_picture_available', 'present_again'])
        if rebound != selected:
            raise RuntimeError('presentation owner changed during acceptance')
        report['status'] = 'passed'
    except Exception as error:
        report['status'] = 'failed'
        report['error'] = str(error)
    (out / 'gpu-presentation.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report))
    return report['status'] != 'passed'

if __name__ == '__main__':
    sys.exit(main())
