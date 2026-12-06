#!/usr/bin/env python3
"""Compare shipping strip sampling against independently edge-padded textures on Vulkan."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess

from vulkan_fixture import HEADERS, ROOT, library_path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    args = parser.parse_args()
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    shader_root = ROOT/'upstream/runtime/engine/vulkan/shaders'
    fixture = ROOT/'tests/title_strip_sampling_vulkan.cpp'
    paths = [path for path in sorted(shader_root.rglob('*')) if path.is_file()]
    paths += [fixture, ROOT/'tests/vulkan_offscreen.hpp', HEADERS/'at1/vulkan.h', Path(__file__)]

    def hashes():
        return {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}

    inputs = hashes()
    binary = work/'title-strip-vulkan'
    vulkan = library_path()
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I'+str(HEADERS), str(fixture), str(vulkan), f'-Wl,-rpath,{vulkan.parent}', '-o', str(binary),
    ], check=True, timeout=90)
    completed = subprocess.run([binary], capture_output=True, text=True, timeout=180)
    if completed.returncode:
        raise RuntimeError(completed.stdout + completed.stderr)
    adapter, *rows = completed.stdout.splitlines()
    results = [json.loads(row) for row in rows]
    if inputs != hashes():
        raise RuntimeError('source changed during strip readback')
    report = {
        'adapter': {'device': adapter, 'backend_type': 'Vulkan'},
        'graphics': 'native-vulkan',
        'reference': 'shipping shader with independent edge-padded decoded strips and unchanged vertices',
        'source_sha256': inputs,
        'cases': results,
        'pixels_checked': sum(case['pixels'] for case in results),
    }
    (work/'report.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
