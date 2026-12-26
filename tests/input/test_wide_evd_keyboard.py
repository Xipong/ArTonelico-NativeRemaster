"""Source-bound EVD keyboard regression; no window, game, renderer or save."""
import os
import re
from pathlib import Path
import shutil

import pytest

from native_input_link_profiles import PC_DESKTOP_LINK_MODULES
from sdl_host_build import sdl_flags

from native_fixture_build import NativeProgram, WARNINGS, SECTIONS, run_native
from test_desktop_pointer_coordinator import ROOT, transformed


def part(unit, start, end):
    text = unit.read_text()
    return text[text.index(f'L_{start:08X}:'):text.index(f'L_{end:08X}:')]


def wrap(name, body):
    labels = set(re.findall(r'^(L_[A-F0-9]+):', body, re.M))
    missing = set(re.findall(r'goto (L_[A-F0-9]+);', body)) - labels
    traps = ''.join(f'{label}: throw std::runtime_error("unexpected edge {label}");\n'
                    for label in sorted(missing))
    return f'void {name}(Cpu &c, unsigned, unsigned depth) {{\n{body}{traps}}}\n'


def test_acknowledged_wide_evd_routes_real_keyboard_to_native_result(transformed, tmp_path):
    elf = Path(os.environ['AT1_ELF'])
    cxx = os.environ.get('CXX') or shutil.which('clang++')
    if not cxx:
        pytest.skip('existing C++20 compiler unavailable')
    sdl, _ = sdl_flags()

    units = transformed
    selector = units / 'unit_0007.cpp'
    menu = units / 'unit_006F.cpp'
    evd = units / 'unit_0023.cpp'
    entry = units / 'unit_0022.cpp'
    parser = units / 'unit_0025.cpp'
    bodies = ''.join(wrap(name, part(unit, start, end)) for name, unit, start, end in [
        ('selector', selector, 0x11e830, 0x11efbc),
        ('move', selector, 0x11efbc, 0x11f238),
        ('page', selector, 0x11f238, 0x11f31c),
        ('scroll', selector, 0x11f31c, 0x11f3d0),
        ('clear_cells', selector, 0x11f3d0, 0x11f3fc),
        ('enable_cells', selector, 0x11f420, 0x11f540),
        ('draw_complete', menu, 0x2bee10, 0x2bee40),
        ('menu_update', menu, 0x2bec40, 0x2bec78),
        ('evd_update', evd, 0x18c034, 0x18c0d4),
    ])
    # Execute the authenticated callbacks at the entry and parser barriers,
    # without invoking unrelated resource construction or script processing.
    for name, unit, pc in [('choice_enter', entry, 0x18bdd0), ('choice_parser', parser, 0x195d74)]:
        code = unit.read_text().split(f'L_{pc:08X}:\n', 1)[1]
        hook = next(line for line in code.splitlines()[:5] if '::session().before_instruction(' in line)
        bodies += f'void {name}(Cpu &c) {{\n{hook}\n}}\n'
    (tmp_path / 'wide_evd_slices.inc').write_text(bodies)
    runtime = ROOT / 'upstream/runtime'
    source = ROOT / 'native'
    binary = tmp_path / 'wide-evd'
    NativeProgram(
        (*(source / (module + '.cpp') for module in PC_DESKTOP_LINK_MODULES),
         ROOT / 'tests/input/wide_evd_keyboard.cpp'),
        includes=(tmp_path, runtime/'host', runtime/'engine/include', runtime/'runtime/include', source),
        flags=('-O1', *WARNINGS, '-Wno-unused-label', '-Wno-unused-parameter', *SECTIONS, '-pthread', *sdl),
        link=('-Wl,--gc-sections',), compiler=cxx, compiler_env=None,
    ).build(binary)
    run_native(binary, elf, expect=('wide EVD original keyboard focus and result PASS',), timeout=120)
