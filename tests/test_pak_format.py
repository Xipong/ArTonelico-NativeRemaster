"""Typed AT1PAK01 boundary, with no game assets or third-party SDK."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def test_typed_wire_boundary(tmp_path):
    binary = tmp_path / 'pak-format'
    flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread']
    if os.environ.get('AT1_FILE_IO_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie']
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), *flags,
                    '-I' + str(ROOT / 'native'), str(ROOT / 'tests/pak_format_cpu.cpp'),
                    str(ROOT / 'native/at1_game_data_pak.cpp'), '-o', str(binary)], check=True)
    result = subprocess.run([str(binary)], check=True, capture_output=True, text=True)
    assert 'typed_pak_format_checks=14' in result.stdout


def test_runtime_mirrors():
    for suffix, target in [('cpp', 'src'), ('hpp', 'include')]:
        assert (ROOT / f'native/at1_game_data_pak.{suffix}').read_bytes() == (
            ROOT / f'upstream/runtime/runtime/{target}/at1_game_data_pak.{suffix}').read_bytes()
