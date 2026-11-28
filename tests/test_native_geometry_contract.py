import os
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]

def test_native_geometry_contract(tmp_path):
    native = ROOT / 'native' / 'at1_geometry.hpp'
    mirror = ROOT / 'upstream/runtime/runtime/include/at1_geometry.hpp'
    assert native.read_bytes() == mirror.read_bytes()
    exe = tmp_path / 'geometry-contract'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-O2',
                    '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
                    '-fno-sanitize-recover=all', '-I' + str(native.parent),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/src/gs/gpu'),
                    str(ROOT / 'tests/native_geometry_contract_cpu.cpp'),
                    '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
