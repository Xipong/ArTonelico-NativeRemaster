"""Source inputs and sanitizer builds for the effect-author comparisons."""
import os
from pathlib import Path
import sys

import pytest

from native_fixture_build import NativeProgram, ROOT, SANITIZERS, run_native

HERE = Path(__file__).resolve().parent
ENGINE = ROOT / 'upstream/runtime/engine'
RUNTIME = ENGINE.parent / 'runtime/include'


def effect_inputs(required, reason='requires pinned retail ELF/AOT'):
    elf, generated = os.getenv('AT1_ELF'), os.getenv('AT1_SYSTEM_MENU_GENERATED')
    if not elf or not generated:
        if os.getenv('GITHUB_ACTIONS') or os.getenv('AT1_REQUIRE_AOT'):
            pytest.fail(required)
        pytest.skip(reason)
    tools = str(ROOT / 'tools')
    if tools not in sys.path:
        sys.path.insert(0, tools)
    return Path(elf), Path(generated)


def screen_source(unit):
    source = Path(os.environ.get('AT1_GENERATED', '')) / f'unit_{unit}.cpp'
    if not source.is_file():
        pytest.skip('requires raw retail AOT in AT1_GENERATED')
    return source.parent, source.read_text()


def run_screen_source(folder, name, code):
    source = folder / f'{name}.cpp'
    source.write_text(code)
    binary = NativeProgram(
        (source,), includes=('native', RUNTIME, ENGINE / 'include'),
        flags=('-iquote', HERE, '-mavx2', '-O1', '-g', *SANITIZERS),
        compiler='g++', timeout=90,
    ).build(folder / name)
    run_native(binary, environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})


def author_program(*sources, includes, flags=(), timeout=90):
    return NativeProgram(
        tuple(HERE / source for source in sources), includes=includes,
        flags=('-O1', *flags, '-fsanitize=address,undefined', '-fno-sanitize-recover=all'),
        compiler=os.environ.get('CXX', 'clang++'), compiler_env='AT1_EFFECT_TRACE_CXX', timeout=timeout,
    )
