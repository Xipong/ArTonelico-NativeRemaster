#!/usr/bin/env python3
"""Execute current GPU/host presentation owners; optionally check the Windows TU."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys

from test_gpu_present_ack import (
    OLDER_SOURCE_CASES, PROJECT, RUNTIME, RETAINED_VISIBILITY_ROUTES, RUNTIME_MOTION_CASES, compile_presentation_fixture,
    presentation_scopes, run_presentation_case,
)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def win(path):
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()


def windows_checks(out, gpu, report):
    workspace = Path('/home/xipong/agent-work-main')
    compiler = shlex.split(os.environ.get('WINDOWS_CXX', str(workspace /
        'toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe')))
    sdk = Path(os.environ.get('AT1_WINDOWS_WGPU_ROOT', str(workspace /
        'toolchains/ps2-native-deps/windows-x64/wgpu-native')))
    env = os.environ.copy()
    env['TEMP'] = env['TMP'] = win(Path(os.environ['AGENT_RUN_DIR']))
    env['WSLENV'] = ':'.join([s for s in env.get('WSLENV', '').split(':')
                            if s and s.split('/')[0] not in ('TEMP', 'TMP')] + ['TEMP', 'TMP'])
    args = [*compiler, '-std=c++20', '-DPS2_GPU', '-fsyntax-only',
            '-I' + win(PROJECT / 'native'), '-I' + win(RUNTIME / 'runtime/include'),
            '-I' + win(RUNTIME / 'runtime/src'), '-I' + win(RUNTIME / 'engine/include'), '-I' + win(sdk / 'include'), win(gpu)]
    result = subprocess.run(args, env=env, capture_output=True, text=True, timeout=240)
    (out / 'gpu-windows-syntax.txt').write_text(result.stdout + result.stderr)
    if result.returncode:
        raise RuntimeError('Windows gpu.cpp syntax: ' + result.stdout + result.stderr)
    report['windows_gpu_syntax'] = 'passed'
    report['windows_runtime'] = 'not run; host CPU fixture and Windows syntax are not PLAYER acceptance'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--linux-only', action='store_true', help='skip the Windows translation-unit syntax check')
    args = parser.parse_args()
    out = Path(os.environ['AGENT_OUT_DIR'])
    gpu = RUNTIME / 'runtime/src/gs/gpu/gpu.cpp'
    selected = presentation_scopes(gpu.read_text())
    inputs = [gpu, RUNTIME / 'host/window.cpp', RUNTIME / 'host/presentation.hpp',
              RUNTIME / 'runtime/src/gs/gpu/at1_hd_textures.cpp', RUNTIME / 'runtime/src/os.cpp',
              RUNTIME / 'engine/motion_presenter.cpp', RUNTIME / 'engine/scene_motion.cpp',
              Path(__file__).resolve(), PROJECT / 'tests/rendering/presentation/test_gpu_present_ack.py',
              PROJECT / 'tests/rendering/presentation/gpu_present_ack_cpu.cpp',
              PROJECT / 'tests/rendering/presentation/gpu_present_slow_fixture.hpp']
    for directory in (RUNTIME / 'runtime/include', RUNTIME / 'runtime/src/gs/gpu',
                      RUNTIME / 'engine/include', PROJECT / 'native'):
        inputs.extend(directory.rglob('*.hpp'))
    sources = {path: digest(path) for path in sorted(set(inputs))}
    report = {
        'scope': 'Actual GPU, host pacing, indexed completion and MotionPresenter owners with controlled scene raster/WGPU APIs; no GPU/game performance claim.',
        'source_sha256': hashlib.sha256(selected.encode()).hexdigest(),
        'sources': {str(path.relative_to(PROJECT)): value for path, value in sources.items()},
        'cases': [], 'status': 'started',
    }
    try:
        binary = compile_presentation_fixture(selected, out, 'gpu-presentation')
        cases = [(mode, arguments) for mode in (0, 1, 2)
                 for arguments in [(), ('slow-motion',), ('field-history',),
                     *(('slow-motion', case) for case in OLDER_SOURCE_CASES),
                     *(('runtime-motion', case) for case in RUNTIME_MOTION_CASES)]]
        cases += [(2, ('motion-no-candidate',)), (0, ('optional-finish',)), (2, ('optional-finish',))]
        cases += [(mode, ('retained-visibility', backend)) for mode, backend in RETAINED_VISIBILITY_ROUTES]
        for mode, arguments in cases:
            name = '-'.join(arguments) or 'acknowledgement'
            result = run_presentation_case(binary, mode, *arguments)
            log = f'gpu-present-{mode}-{name}.txt'
            (out / log).write_text(result.stdout + result.stderr)
            report['cases'].append({'case': name, 'submit_thread': mode,
                                    'returncode': result.returncode, 'log': log})
            if result.returncode:
                raise RuntimeError(f'{name} mode {mode}: ' + result.stdout + result.stderr)
        if args.linux_only:
            report['windows_gpu_syntax'] = 'not run (--linux-only)'
        else:
            windows_checks(out, gpu, report)
        if any(digest(path) != value for path, value in sources.items()):
            raise RuntimeError('presentation sources changed during acceptance')
        report['status'] = 'passed'
    except Exception as error:
        report['status'] = 'failed'
        report['error'] = str(error)
    (out / 'gpu-presentation.json').write_text(json.dumps(report, indent=2) + '\n')
    summary = {key: report[key] for key in
               ('scope', 'source_sha256', 'status', 'windows_gpu_syntax', 'windows_runtime', 'error')
               if key in report}
    summary.update(cases=len(report['cases']), report=str(out / 'gpu-presentation.json'))
    print(json.dumps(summary))
    return report['status'] != 'passed'


if __name__ == '__main__':
    sys.exit(main())
