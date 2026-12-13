#!/usr/bin/env python3
"""Check resident world geometry across viewport ratios and indexed materials."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from native_renderer_build import build_painter
from vulkan_fixture import HEADERS, library_path, linux_run_env
from vulkan_test_support import G


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    obj = parser.parse_args().work_dir.resolve()
    obj.mkdir(parents=True, exist_ok=True)
    binary = build_painter(obj / 'native-geometry', Path(__file__).with_name('native_geometry_vulkan.cpp'),
                           library_path(), HEADERS, flags=('-O1', '-UNDEBUG', '-DAT1_NATIVE_VULKAN_WITH_RENDERER'),
                           wraps=('at1VkEncoderDispatch',))
    env = linux_run_env(obj, obj / 'cache', drop_prefixes=('PS2_', 'AT1_'), software=True)
    env['PS2_SCALE'] = '1'
    run = subprocess.run([binary, obj], capture_output=True, text=True, env=env, timeout=180)
    print(run.stdout, flush=True)
    print(run.stderr, flush=True)
    result = {'scope': __doc__, 'backend': 'vulkan', 'exit': run.returncode, 'output': run.stdout + run.stderr,
              'gpu_source_sha256': {str(p.relative_to(G)): hashlib.sha256(p.read_bytes()).hexdigest()
                                    for p in sorted((G / 'display').iterdir()) if p.suffix in ('.cpp', '.hpp')}}
    (obj / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
    if run.returncode or any(error in result['output'] for error in ('Validation Error', '[at1-vulkan-validation] ERROR:')):
        raise RuntimeError('resident world Vulkan pixel gate failed')
    # The last 4:3 frame must pass after changing the viewport four times.
    sizes = [line.split()[2] for line in run.stdout.splitlines() if line.startswith('PASS resident-world-pixels ')]
    if sizes != ['384x288', '460x288', '512x288', '672x288', '384x288']:
        raise RuntimeError(f'incomplete viewport round trip: {sizes}')
    for marker in ('World self-sampling at 1x', 'World self-sampling at 2x', 'World offscreen readers',
                   'resident world material', 'native World Z32', 'World native attachment', 'actor rectangle fixed roster'):
        if f'PASS {marker}' not in run.stdout:
            raise RuntimeError(f'missing World pixel check: {marker}')


if __name__ == '__main__':
    main()
