"""Production kernel setter + coordinator + exact private AOT, CPU only.
Controlled renderer/scheduler endpoints, no game launch or user-data writes.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import os
import shutil
import subprocess
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/'tools'))
from native_compilation_fixture import compilation, compile_sources
from aot_slices import unit_file
import recipe_source as fixture
from items_kernel_sources import build_kernel_fixture, ITEMS_KERNEL_SOURCES


def checked(args):
    p = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=120)
    assert p.returncode == 0, p.stdout+p.stderr
    return p.stdout


def test_recipe_composed_source_and_runtime(tmp_path, desktop_text_inputs):
    elf, wide_stage = desktop_text_inputs
    cxx = os.environ.get('CXX') or shutil.which('clang++')
    if not cxx:
        pytest.skip('existing Clang C++20 unavailable')
    second, final = tmp_path / 'pointer', tmp_path / 'recipe'
    compilation('pointer').write(second)
    product = compilation('recipe_pointer')
    product.write(final)
    hooks = product.stages['recipe_pointer']['hooks']
    assert '0011E870' not in hooks
    assert hooks['0011E900']['callee'].endswith('.selector_pressed')
    selector = 'unit_0007.cpp'
    before, after = ((stage/selector).read_text() for stage in (second, final))
    # The Recipe confirm read is still shared with the preceding desktop
    # stage. Its unit now also carries Shop Cancel and quantity ownership.
    def confirm_body(text):
        return text[text.index('L_0011E830:\n'):text.index('L_0011E8C0:\n')]
    assert confirm_body(before) == confirm_body(after)
    assert before != after
    with pytest.raises(ValueError, match='raw translation'):
        compile_sources(final, elf)
    # The screen stage replaces provisional rendering calls in these units.
    # The composition suite compiles every final unit. Here the extracted
    # Recipe hooks are compiled and executed with the current coordinator.
    # Reuse the existing private-source witness, retaining every original trap.
    generated = Path(os.environ.get('AT1_GENERATED', wide_stage))
    bodies = fixture.retail_recipe_bodies(generated, elf)
    # Original production seams from authenticated composed bodies, not substitutes.
    from native_input_plan import RECIPE_SITES
    hooks = {}
    for pc, _ in RECIPE_SITES:
        text = (final/unit_file(pc)).read_text()
        anchor = f'L_{pc:08X}:\n'
        block = text[text.index(anchor)+len(anchor):].split('\nL_', 1)[0]
        calls = [line for line in block.splitlines(True) if '.recipe_observe(' in line]
        assert len(calls) == 1
        hooks[pc] = calls[0]
    bodies = bodies.replace(' check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");\n', hooks[0x117e68])
    bodies = bodies.replace(' check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");\n', hooks[0x142704])
    for pc in (0x142338, 0x3132e8):
        bodies = bodies.replace(f'L_{pc:08X}:\n', f'L_{pc:08X}:\n'+hooks[pc], 1)
    start, end = bodies.index('void input_native(Cpu &c,'), bodies.index('void accept_native(Cpu &c,')
    bodies = bodies[:start]+fixture.wrap('input_native', fixture.part((final/'unit_0007.cpp').read_text(), 0x11e830, 0x11efbc))+bodies[end:]
    seams = ''.join(f'void seam_{pc:x}(Cpu &c){{{line}}}\n' for pc, line in hooks.items())
    source = tmp_path/'recipe-desktop.cpp'
    source.write_text(fixture.desktop_program(bodies + seams))
    binary = tmp_path/'recipe-desktop'
    build_kernel_fixture(source, binary, ITEMS_KERNEL_SOURCES,
                         ['-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label',
                          '-Wno-unused-parameter', '-Wno-unused-function'], compiler=[cxx])
    assert 'recipe desktop kernel/coordinator PASS' in checked([binary, elf])
    for case in range(8):
        checked([binary, elf, case])
