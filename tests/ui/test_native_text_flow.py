"""The independent planner and its real RAM-to-token dialogue consumer."""
if __name__ == '__main__':
    import sys
    from pathlib import Path
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import os
from native_fixture_build import NativeProgram, NativeTestCase, native_case, SECTIONS, SANITIZERS


class NativeTextFlow(NativeTestCase):
    program = tuple(NativeProgram(
        (f'tests/{name}.cpp', *(('native/at1_story_controls.cpp',) if name.endswith('consumer') else ()),),
        includes=('native', 'upstream/runtime/runtime/include'),
        flags=('-O1', *SECTIONS, *SANITIZERS), link=('-Wl,--gc-sections',),
        compiler='g++', timeout=90,
    ) for name in ('native_text_flow_cpu', 'native_text_flow_consumer'))
    environment = staticmethod(lambda: {'ASAN_OPTIONS': os.environ.get('ASAN_OPTIONS', '') + ':detect_leaks=0'})
    test_flow_and_dialogue_consumer = native_case(timeout=15)


if __name__ == '__main__':
    import unittest
    unittest.main()
