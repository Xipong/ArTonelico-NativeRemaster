"""Same offscreen workload through the production 2/3/4 indexed-credit policy."""
import os
from pathlib import Path
import re
import subprocess

import pytest

from rendering.presentation.test_gpu_present_ack import scope


def test_live_submission_depths(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_WGPU_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_WGPU_ROOT to pinned wgpu-native for headless Vulkan')
    sdk = Path(sdk_root).resolve()
    lib = (sdk / 'lib/libwgpu_native.so').resolve(strict=True)
    tests = Path(__file__).resolve().parent
    root = tests.parent
    runtime = Path(os.environ.get('AT1_RUNTIME_ROOT', root / 'upstream/runtime'))
    source = (runtime / 'runtime/src/gs/gpu/gpu.cpp').read_text()
    policy = scope(source, 'struct LiveSubmissions {')
    # Only change the compile-time capacity; all admission, indexed waits and
    # receipt storage/retirement code are the production scopes.
    assert policy.count('limit = 2, capture_limit = 1') == 1
    policy = policy.replace('limit = 2, capture_limit = 1',
                            'limit = AT1_TEST_DEPTH, capture_limit = 1')
    (tmp_path / 'live_submission_policy.hpp').write_text(policy + ' g_live_submissions;\n')
    runtime_dir = tmp_path / 'runtime'
    runtime_dir.mkdir(mode=0o700)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime_dir), 'XDG_CACHE_HOME': str(tmp_path / 'cache')}
    digests = set()
    for depth in (2, 3, 4):
        binary = tmp_path / f'live-depth-{depth}'
        subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra',
                        '-Werror', f'-DAT1_TEST_DEPTH={depth}', '-I', sdk / 'include', '-I', tmp_path,
                        tests / 'live_submission_depth_wgpu.cpp', f'-Wl,-rpath,{lib.parent}',
                        lib, '-pthread', '-o', binary], check=True, timeout=60)
        result = subprocess.run([binary], check=True, timeout=30, capture_output=True, text=True, env=env)
        print(result.stdout + result.stderr)
        proof = re.search(rf'PASS depth={depth} digest=([0-9a-f]+) peak=(\d+) waits=(\d+) partial=(\d+)',
                          result.stdout)
        assert proof and 1 <= int(proof[2]) <= depth
        digests.add(proof[1])
    assert len(digests) == 1
