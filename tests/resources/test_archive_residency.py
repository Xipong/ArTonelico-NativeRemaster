"""Exercise the mounted archive owner with controlled reads and validation."""

import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_archive_residency_and_concurrent_leases(tmp_path):
    binary = tmp_path / 'archive-residency'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-pthread',
        '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        '-no-pie', '-I' + str(ROOT / 'native'),
        ROOT / 'tests/resources/archive_residency_cpu.cpp', '-o', binary,
    ], check=True, timeout=90)
    subprocess.run([binary], check=True, timeout=30)


def test_archive_retirement_does_not_hold_other_readers(tmp_path):
    binary = tmp_path / 'archive-retirement'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-pthread',
        '-I' + str(ROOT / 'native'), ROOT / 'tests/resources/archive_retirement_cpu.cpp',
        '-Wl,--wrap=_ZdlPv,--wrap=_ZdlPvm', '-o', binary,
    ], check=True, timeout=90)
    subprocess.run([binary], check=True, timeout=15)
