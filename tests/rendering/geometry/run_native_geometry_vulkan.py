#!/usr/bin/env python3
"""Check resident world geometry across viewport ratios and indexed materials."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from native_renderer_build import build_painter
from vulkan_fixture import HEADERS, library_path
from vulkan_test_support import G


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    obj = parser.parse_args().work_dir.resolve()
    obj.mkdir(parents=True, exist_ok=True)
    binary = build_painter(obj / 'native-geometry', Path(__file__).with_name('native_geometry_vulkan.cpp'),
                           library_path(), HEADERS, flags=('-O1', '-UNDEBUG', '-DAT1_NATIVE_VULKAN_WITH_RENDERER'))
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_SCALE='1', AT1_TEST_SOFTWARE_ADAPTER='1', XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj / 'cache'))
    run = subprocess.run([binary, obj], capture_output=True, text=True, env=env, timeout=180)
    print(run.stdout, flush=True)
    print(run.stderr, flush=True)
    result = {'scope': __doc__, 'backend': 'vulkan', 'exit': run.returncode, 'output': run.stdout + run.stderr,
              'gpu_source_sha256': {str(p.relative_to(G)): hashlib.sha256(p.read_bytes()).hexdigest()
                                    for p in sorted((G / 'display').iterdir()) if p.suffix in ('.cpp', '.hpp')}}
    (obj / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
    if run.returncode or 'Validation Error' in run.stderr:
        raise RuntimeError('resident world Vulkan pixel gate failed')


if __name__ == '__main__':
    main()
