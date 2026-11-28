"""Compile the production compatibility header without GS or WebGPU dependencies."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]

class RtNearestCompatTest(unittest.TestCase):
    def test_header_contract(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / 'rt-compat'
            command = [os.environ.get('CXX', 'g++'), '-std=c++20', '-O1',
                       '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                       '-fno-sanitize-recover=all', '-no-pie',
                       '-I' + str(ROOT / 'upstream/runtime/runtime/src'),
                       str(ROOT / 'tests/rendering/materials/rt_nearest_compat_cpu.cpp'), '-o', str(binary)]
            subprocess.run(command, check=True)
            subprocess.run([str(binary)], check=True,
                           env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0'))

if __name__ == '__main__':
    unittest.main()
