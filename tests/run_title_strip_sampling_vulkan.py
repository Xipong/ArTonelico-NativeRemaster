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


def parse_results(stdout):
    """Require the full independently padded strip sampling matrix."""
    rows = stdout.splitlines()
    if not rows or not rows[0].strip():
        raise ValueError('missing Vulkan adapter')
    adapter, *rows = rows
    results = [json.loads(row) for row in rows]
    expected = {(w, h, linear, clamp, False, False)
                for w, h in ((1924, 1436), (2557, 1439))
                for linear in (False, True) for clamp in (False, True)}
    expected.update((1280, 896, linear, False, True, True) for linear in (False, True))
    for case in results:
        w, h = case['extent']
        key = (w, h, case['linear'], case['clamp'], case['mirrored_v'], case['scissor'])
        if (key not in expected or any(type(case[name]) is not bool for name in
                                       ('linear', 'clamp', 'mirrored_v', 'scissor'))
                or type(case['pixels']) is not int or case['pixels'] != w*h
                or type(case['bad_pixels_before']) is not int
                or not 100 < case['bad_pixels_before'] <= case['pixels']
                or case['bad_pixels_after'] != 0 or case['max_rgba_error_after'] != 0
                or case['interior_byte_identical'] is not True):
            raise ValueError('invalid strip sampling case')
        expected.remove(key)
    if expected:
        raise ValueError('incomplete strip sampling matrix')
    return adapter, results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', type=Path, required=True)
    args = parser.parse_args()
    work = args.work_dir.resolve()
    work.mkdir(parents=True, exist_ok=True)
    shader_root = ROOT/'upstream/runtime/core/engine/vulkan/shaders'
    fixture = ROOT/'tests/title_strip_sampling_vulkan.cpp'
    paths = [path for path in sorted(shader_root.rglob('*')) if path.is_file()]
    paths += [fixture, ROOT/'tests/vulkan_offscreen.hpp', HEADERS/'at1/vulkan.h', Path(__file__)]

    def hashes():
        return {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}

    inputs = hashes()
    binary = work/'title-strip-vulkan'
    vulkan = library_path()
    library_hash = hashlib.sha256(vulkan.read_bytes()).hexdigest()
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I'+str(HEADERS), str(fixture), str(vulkan), f'-Wl,-rpath,{vulkan.parent}', '-o', str(binary),
    ], check=True, timeout=90)
    completed = subprocess.run([binary], capture_output=True, text=True, timeout=180)
    if completed.returncode:
        raise RuntimeError(completed.stdout + completed.stderr)
    adapter, results = parse_results(completed.stdout)
    if inputs != hashes() or library_hash != hashlib.sha256(vulkan.read_bytes()).hexdigest():
        raise RuntimeError('source changed during strip readback')
    report = {
        'adapter': {'device': adapter, 'backend_type': 'Vulkan'},
        'graphics': 'native-vulkan',
        'reference': 'fixture SDK shader with independent edge-padded decoded strips and unchanged vertices',
        'fixture_sdk_sha256': library_hash,
        'source_sha256': inputs,
        'cases': results,
        'pixels_checked': sum(case['pixels'] for case in results),
    }
    (work/'report.json').write_text(json.dumps(report, indent=2)+'\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
