"""Owned HD sources and immutable palette history."""
import os
from pathlib import Path
import tempfile
import unittest

from native_fixture_build import NativeProgram, ROOT, WARNINGS, run_native


def check_hd(source, marker):
    gpu = Path(os.environ.get('AT1_RUNTIME_ROOT', ROOT / 'upstream/runtime')) / 'runtime/src/render/gpu'
    flags = ('-O1', '-g', '-ffp-contract=off', '-pthread', *WARNINGS)
    if os.environ.get('AT1_HD_SANITIZE') == '1':
        flags += ('-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie')
    program = NativeProgram((source, gpu / 'at1_hd_textures.cpp'), (gpu, 'native', 'tests'),
                            flags, compiler='g++', timeout=180)
    with tempfile.TemporaryDirectory(prefix='native-hd-') as name:
        work = Path(name)
        run_native(program.build(work / 'probe'), work / 'textures',
                   drop_prefixes=('PS2_',), expect=(marker,), timeout=90)


class NativeHD(unittest.TestCase):
    def test_owned_sources_keep_frozen_dds_names_and_palette_history(self):
        check_hd('tests/native_hd_owned_source_cpu.cpp', 'NATIVE_HD_OWNED_SOURCE PASS')


if __name__ == '__main__':
    unittest.main()
