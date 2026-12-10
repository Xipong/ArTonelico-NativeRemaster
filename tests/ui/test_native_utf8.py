"""Shared decoder and actual caption intake; no game assets or GPU required."""
if __name__ == '__main__':
    import sys
    from pathlib import Path
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import os
from native_fixture_build import NativeProgram, NativeTestCase, native_case, SECTIONS, SANITIZERS


class NativeUtf8(NativeTestCase):
    program = tuple(NativeProgram(
        (f'tests/{name}.cpp',),
        includes=('native', 'upstream/runtime/runtime/include'),
        flags=('-O1', *SECTIONS, *SANITIZERS), link=('-Wl,--gc-sections',),
        compiler='g++', timeout=90,
    ) for name in ('native_utf8_cpu', 'native_label_utf8_cpu', 'native_quickmenu_utf8_cpu'))
    environment = staticmethod(lambda: {'ASAN_OPTIONS': os.environ.get('ASAN_OPTIONS', '') + ':detect_leaks=0'})
    test_decoder_and_caption_consumer = native_case(timeout=15)


if __name__ == '__main__':
    import unittest
    unittest.main()
