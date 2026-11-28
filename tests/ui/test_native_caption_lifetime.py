"""Original scheduler and DMAC bodies with real scratch caption sidecar ownership."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import subprocess

import pytest

from rendering.presentation.test_gpu_present_ack import scope


ROOT = Path(__file__).resolve().parents[2]


@pytest.fixture(scope='module')
def caption_lifetime_cpu(tmp_path_factory):
    out = tmp_path_factory.mktemp('caption_lifetime')
    runtime = ROOT / 'upstream/runtime/runtime'
    for name, source, marker in (
        ('actual_preempt.inc', 'system.cpp', 'bool preempt(Cpu &c) {'),
        ('actual_dma.inc', 'dmac.cpp', 'void deliver(int ch,'),
    ):
        body = scope((runtime / 'src' / source).read_text(), marker)
        (out / name).write_text(body + '\n')
    executable = out / 'caption-lifetime'
    subprocess.run([
        'g++', '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I' + str(out), '-I' + str(ROOT / 'native'), '-I' + str(runtime / 'include'),
        '-I' + str(runtime / 'src'), '-I' + str(runtime.parent / 'engine/include'),
        str(ROOT / 'tests/ui/native_caption_lifetime_cpu.cpp'), '-o', str(executable),
    ], check=True, timeout=45)
    return executable


@pytest.mark.parametrize('scenario', [
    'refill', 'ram', 'empty-bank', 'both-banks', 'short-dma', 'range',
    'unwind', 'event-aba', 'kernel-yield', 'kernel-aba',
    'portrait-kernel-yield', 'portrait-kernel-aba', 'portrait-state-request',
])
def test_native_caption_survives_only_its_owner_lifetime(caption_lifetime_cpu, scenario):
    subprocess.run([str(caption_lifetime_cpu), scenario], check=True, timeout=10)
