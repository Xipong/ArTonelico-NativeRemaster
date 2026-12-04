"""Same offscreen workload through the production 2/3/4 indexed-credit policy."""
import os
from pathlib import Path
import re
import subprocess

import pytest

from rendering.presentation.test_gpu_present_ack import scope


def test_live_submission_depths(tmp_path):
    sdk_root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not sdk_root:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT to the direct HAL fixture SDK for headless Vulkan')
    sdk = Path(sdk_root).resolve()
    lib = (sdk / 'lib/libat1_vulkan_hal.so').resolve(strict=True)
    tests = Path(__file__).resolve().parent
    root = tests.parent
    runtime = Path(os.environ.get('AT1_RUNTIME_ROOT', root / 'upstream/runtime'))
    source = (runtime / 'runtime/src/render/gpu/gpu.cpp').read_text()
    policy = scope(source, 'struct LiveSubmissions {')
    (tmp_path / 'live_submission_policy.hpp').write_text(policy + ' g_live_submissions;\n')
    runtime_dir = tmp_path / 'runtime'
    runtime_dir.mkdir(mode=0o700)
    env = {**os.environ, 'XDG_RUNTIME_DIR': str(runtime_dir), 'XDG_CACHE_HOME': str(tmp_path / 'cache')}
    digests = set()
    binary = tmp_path / 'live-depth'
    subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-Wall', '-Wextra',
                    '-Werror', '-I', sdk / 'include', '-I', tmp_path,
                    tests / 'live_submission_depth_vulkan.cpp', f'-Wl,-rpath,{lib.parent}',
                    lib, '-pthread', '-o', binary], check=True, timeout=60)
    key = 'AT1_GPU_SUBMISSION_DEPTH_QA'
    overlap_key = 'AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA'
    env.pop(key, None)
    env.pop(overlap_key, None)
    cases = ((None, 2, '0'), ('2', 2, '0'), ('3', 3, '0'), ('4', 4, '0'),
             ('4x', 2, '0'), ('5', 2, '0'), ('2', 2, '1'), (None, 2, None))
    for value, depth, overlap_setting in cases:
        case_env = env if value is None else env | {key: value}
        if overlap_setting is not None:
            case_env = case_env | {overlap_key: overlap_setting}
        overlap = overlap_setting != '0'
        result = subprocess.run([binary], check=True, timeout=30, capture_output=True, text=True,
                                env=case_env)
        print(result.stdout + result.stderr)
        proof = re.search(rf'PASS depth={depth} digest=([0-9a-f]+) peak=(\d+) waits=\d+ partial=\d+ '
                          rf'optional=\d+ overlap={int(overlap)}', result.stdout)
        assert proof and 1 <= int(proof[2]) <= depth
        digests.add(proof[1])
    assert len(digests) == 1
