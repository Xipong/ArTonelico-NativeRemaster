"""Run the retail Extra viewer dispatch and draw handlers against their original menu tables."""
import os
import shutil

import pytest

from aot_slices import emit_fixture
from native_fixture_build import NativeProgram, SANITIZERS, run_native
from retail_test_inputs import private_path


HANDLERS = {
    "gallery_map": [(0x2d7128, 0x2d7250)],
    "gallery_update": [(0x2d7424, 0x2d75f4)],
    "gallery_draw": [(0x2d7340, 0x2d73e0)],
    "grath_init": [(0x2d658c, 0x2d6620)],
    "grath_activate": [(0x2d66b4, 0x2d66f0)],
    "grath_update": [(0x2d66f0, 0x2d685c)],
    "grath_draw": [(0x2d663c, 0x2d66b4)],
    "reyv_initialize": [(0x2d4c8c, 0x2d4dec)],
    "reyv_update": [(0x2d4dec, 0x2d4f18)],
    "child_initialize": [(0x2d4f18, 0x2d4fe8)],
    "child_update": [(0x2d4fe8, 0x2d5110)],
    "stage2_update": [(0x2d51dc, 0x2d5280)],
    "stage4_initialize": [(0x2d55bc, 0x2d5668)],
    "stage4_update": [(0x2d5668, 0x2d56bc)],
    "stage5_update": [(0x2d58a8, 0x2d5984)],
    "reyv_draw": [(0x2d4928, 0x2d4b7c)],
}
CASES = {
    "gallery_source": "Gallery source PASS",
    "grathnode_source": "Grathnode source PASS",
    "reyvateil_source": "Reyvateil source PASS",
    "reyvateil_child_source": "Reyvateil child source PASS",
    "reyvateil_deeper_source": "Reyvateil deeper source PASS",
    "reyvateil_draw": "Reyvateil draw PASS",
}


@pytest.fixture(scope='module')
def viewers(tmp_path_factory):
    elf = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    if elf is None or not elf.is_file() or any(not os.getenv(name) for name in (
            'AT1_TRANSLATOR', 'AT1_ENTRIES', 'AT1_GENERATED')):
        pytest.skip('private retail translation inputs unavailable')
    if not os.environ.get('CXX') and not shutil.which('c++'):
        pytest.skip('C++20 compiler unavailable')
    directory = tmp_path_factory.mktemp('viewers')
    emit_fixture(directory, HANDLERS, namespace='viewers', boundary='viewer_call', elf=elf)
    program = NativeProgram(('tests/extra_viewers.cpp',),
                            includes=(directory, 'upstream/runtime/runtime/include'),
                            flags=('-O1', *SANITIZERS), timeout=90)
    return program.build(directory / 'viewer'), elf


@pytest.mark.parametrize('name', CASES)
def test_viewer(name, viewers):
    binary, elf = viewers
    env = {'ASAN_OPTIONS': os.environ.get('ASAN_OPTIONS', '') + ':detect_leaks=0'}
    run_native(binary, name, elf, environment=env, expect=(CASES[name],))
