"""Source-bound EVD keyboard regression; no window, game, renderer or save."""
import os
import re
import shlex
import shutil
import subprocess

import pytest

from test_desktop_pointer_coordinator import ROOT, checked, transformed
from test_native_pointer import HARNESS as POINTER_FIXTURE


def part(unit, start, end):
    text = unit.read_text()
    return text[text.index(f'L_{start:08X}:'):text.index(f'L_{end:08X}:')]


def wrap(name, body):
    labels = set(re.findall(r'^(L_[A-F0-9]+):', body, re.M))
    missing = set(re.findall(r'goto (L_[A-F0-9]+);', body)) - labels
    traps = ''.join(f'{label}: throw std::runtime_error("unexpected edge {label}");\n'
                    for label in sorted(missing))
    return f'void {name}(Cpu &c, unsigned, unsigned depth) {{\n{body}{traps}}}\n'


def test_acknowledged_wide_evd_routes_real_keyboard_to_native_result(transformed, desktop_text_inputs, tmp_path):
    elf, _ = desktop_text_inputs
    cxx = os.environ.get('CXX') or shutil.which('clang++')
    if not cxx:
        pytest.skip('existing C++20 compiler unavailable')
    if os.environ.get('SDL2_INCLUDE_DIR'):
        sdl = ['-I' + os.environ['SDL2_INCLUDE_DIR']]
    elif shutil.which('sdl2-config'):
        sdl = shlex.split(subprocess.check_output(['sdl2-config', '--cflags'], text=True))
    else:
        pytest.skip('SDL2 headers unavailable (set SDL2_INCLUDE_DIR)')

    _, units, _ = transformed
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
    fixture = POINTER_FIXTURE.split('void fixture() {', 1)[1].split('Event event(', 1)[0]
    fixture = fixture.replace('std::fill(ram.begin(),ram.end(),0);', '')
    (tmp_path / 'wide_evd_slices.inc').write_text('void fixture() {' + fixture + bodies)
    runtime = ROOT / 'upstream/runtime'
    # Compile the actual shipped mirror; require the canonical source to match.
    source = runtime / 'runtime/src'
    modules = ('at1_pointer', 'at1_pointer_runtime', 'at1_crafting_pointer', 'at1_dialogue_pointer',
               'at1_recipe_pointer', 'at1_items_pointer', 'at1_items_categories', 'at1_items_confirmation',
               'at1_items_target', 'at1_shop_pointer', 'at1_battle_pointer', 'at1_input_prompts',
               'at1_desktop_pointer', 'at1_system_menu', 'at1_widescreen')
    assert (source / 'at1_desktop_pointer.cpp').read_bytes() == (ROOT / 'native/at1_desktop_pointer.cpp').read_bytes()
    binary = tmp_path / 'wide-evd'
    checked([cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label',
             '-Wno-unused-parameter', '-pthread', *sdl, '-I' + str(tmp_path), '-I' + str(runtime/'host'),
             '-I' + str(runtime/'runtime/include'), *[source / (module + '.cpp') for module in modules],
             ROOT / 'tests/input/wide_evd_keyboard.cpp', '-o', binary])
    assert 'wide EVD original keyboard focus and result PASS' in checked([binary, elf])
