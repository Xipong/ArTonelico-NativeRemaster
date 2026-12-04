#!/usr/bin/env python3
"""Compile-only Windows native UI gate. No runtime, GPU, game, input or QA matrix."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime'


sys.path.insert(0, str(ROOT / 'tools'))
from windows_toolchain import require_compiler, windows_env, winpath as win


def main():
    out = Path(os.environ['AGENT_OUT_DIR'])
    compiler = require_compiler()
    sdk = ROOT / 'upstream/runtime/engine/vulkan'
    env = windows_env(Path(os.environ['AGENT_RUN_DIR']))
    rows = []
    sources = ('native/at1_system_menu.cpp', 'upstream/runtime/runtime/src/render/renderer.cpp',
               'upstream/runtime/runtime/src/render/gpu/gpu.cpp', 'upstream/runtime/runtime/src/graphics_sync.cpp',
               'upstream/runtime/runtime/src/system.cpp')
    for source in sources:
        command = [str(compiler), '-std=c++20', '-DPS2_GPU', '-fsyntax-only',
                   '-I' + win(ROOT / 'native'), '-I' + win(RUNTIME / 'runtime/include'),
                   '-I' + win(sdk / 'include'), win(ROOT / source)]
        result = subprocess.run(command, env=env, capture_output=True, text=True, timeout=180)
        rows.append({'source': source, 'sha256': hashlib.sha256((ROOT / source).read_bytes()).hexdigest(),
                     'exit': result.returncode, 'output': result.stdout + result.stderr, 'command': command})
    report = {'scope': 'Windows C++20 syntax only; no link, WGSL compilation or visual/game acceptance',
              'status': 'passed' if all(not row['exit'] for row in rows) else 'failed', 'checks': rows}
    (out / 'native-ui-compile.json').write_text(json.dumps(report, indent=2) + '\n')
    for row in rows:
        print(row['source'], row['exit'], row['output'])
    if report['status'] != 'passed':
        raise SystemExit(1)


if __name__ == '__main__':
    main()
