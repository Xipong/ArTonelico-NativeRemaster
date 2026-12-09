"""Exercise the shared admission executor without proprietary game assets."""
import os
import shutil

import pytest

from native_fixture_build import NativeProgram, WARNINGS


def test_ordered_parallel_admission(tmp_path):
    compiler = os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
    if not compiler:
        pytest.skip('C++20 compiler unavailable')
    NativeProgram(
        ('tests/resources/ordered_admission_cpu.cpp',),
        includes=('native',),
        flags=('-O2', *WARNINGS, '-pthread'),
        compiler=compiler, compiler_env=None, timeout=60,
    ).test(timeout=15)(tmp_path)
