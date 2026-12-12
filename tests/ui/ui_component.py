"""Native UI fixture profiles shared by pytest and stand-alone unittest drivers."""
import os
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_fixture_build import NativeProgram, NativeTestCase, ROOT, SANITIZERS, SECTIONS, WARNINGS, native_case, run_native
from native_ui_text_build import ui_text_sources

RUNTIME = 'upstream/runtime/runtime/include'
ENGINE = 'upstream/runtime/engine/include'
HOST = 'upstream/runtime/host'
CORE = ('native', RUNTIME)
ASAN = {'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'}
NO_LEAKS = {'ASAN_OPTIONS': 'detect_leaks=0'}
DEBUG = ('-g', *WARNINGS)
GC = (*SECTIONS, '-Wl,--gc-sections')
AOT = ('-g', '-ffp-contract=off', *WARNINGS, '-Wno-misleading-indentation', '-Wno-unused-label')


def component(name, *extra, includes=CORE, flags=DEBUG, compiler='g++', **options):
    """The sanitized UI CPU profile. Individual cases own source and include order."""
    return NativeProgram((f'tests/ui/{name}_cpu.cpp', *extra), includes,
                         ('-O1', *flags, *SANITIZERS), compiler=compiler, **options)


def hud(name, *extra):
    return component(name, 'native/at1_widescreen.cpp', *extra, includes=(*CORE, ENGINE),
                     flags=(*DEBUG, '-Wno-misleading-indentation', *GC, '-pthread'))


def text_program(main, *extra, includes=CORE, debug=False, sanitize=True, timeout=90):
    flags = ('-O1', *GC)
    if debug:
        flags += ('-g',)
    if sanitize:
        flags += SANITIZERS
    return NativeProgram((f'tests/{main}.cpp', *extra), includes, flags, compiler='g++', timeout=timeout)


def painter(name, **options):
    return text_program(f'ui/{name}_cpu', *ui_text_sources(ROOT), **options)


class ModelTests(NativeTestCase):
    @staticmethod
    def environment():
        return {'ASAN_OPTIONS': os.environ.get('ASAN_OPTIONS', '') + ':detect_leaks=0'}
