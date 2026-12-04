"""Production kernel setter + coordinator + exact private AOT, CPU only.
Controlled renderer/scheduler endpoints, no game launch or user-data writes.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import importlib
import os
import shutil
import subprocess
import pytest

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT/'upstream/runtime'
sys.path.insert(0, str(ROOT/'tools'))
import instrument_recipe_pointer_units as recipe
import build_windows as build
import test_native_recipe_pointer as fixture
from items_kernel_sources import ITEMS_KERNEL_SOURCES, controlled_geometry


def checked(args):
    p = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=120)
    assert p.returncode == 0, p.stdout+p.stderr
    return p.stdout


def test_recipe_composed_source_and_runtime(tmp_path, desktop_text_inputs):
    elf, wide_stage = desktop_text_inputs
    cxx = os.environ.get('CXX') or shutil.which('clang++')
    if not cxx:
        pytest.skip('existing Clang C++20 unavailable')
    # wide_stage is the authenticated text output, not raw or fully composed
    # AOT. Follow the build's prefix through the immediate Recipe predecessor.
    modes = [mode for mode, _ in build.NATIVE_TRANSFORMS]
    second = wide_stage
    for mode in modes[1:modes.index('recipe_pointer')]:
        module = importlib.import_module(build.hook_script(mode).stem)
        dest = tmp_path / mode
        if mode in ('widescreen', 'fmv'):
            module.instrument(second, dest, elf, module.snapshot(second, elf))
        else:
            module.instrument(second, dest, elf, **({'desktop_modal': True} if mode == 'pointer' else {}))
        if second != wide_stage:
            shutil.rmtree(second)  # only this fixture's previous intermediate
        second = dest
    final = tmp_path/'recipe'
    receipt = recipe.instrument(second, final, elf, desktop_modal=True)
    assert receipt['desktop_modal'] and not receipt['original_setter_adapter_required']
    selector = 'unit_0007.cpp'
    before, after = ((stage/selector).read_text() for stage in (second, final))
    # The Recipe confirm read is still shared with the preceding desktop
    # stage. Its unit now also carries Shop Cancel and quantity ownership.
    def confirm_body(text):
        return text[text.index('L_0011E830:\n'):text.index('L_0011E8C0:\n')]
    assert confirm_body(before) == confirm_body(after)
    assert before != after
    assert recipe.desktop_selector_original(after) == recipe.desktop_original(selector, before)
    for name, digest in receipt['output'].items():
        assert hashlib.sha256((final/name).read_bytes()).hexdigest() == digest
    for name in recipe.UNIT_SHA256:
        with pytest.raises(ValueError):
            recipe.transform_unit(name, (second/name).read_text()+'\n', desktop_modal=True)
        with pytest.raises(ValueError):
            recipe.transform_unit(name, (final/name).read_text(), desktop_modal=True)
    with pytest.raises(ValueError):
        recipe.instrument(final, tmp_path/'twice', elf, desktop_modal=True)
    # The screen stage replaces provisional rendering calls in these units.
    # The composition suite compiles every final unit. Here the extracted
    # Recipe hooks are compiled and executed with the current coordinator.
    inc = ['-I'+str(ROOT/'native'), '-I'+str(RUNTIME/'runtime/include'),
           '-I'+str(RUNTIME/'engine/include'), '-I'+str(RUNTIME/'host')]
    # Reuse the existing private-source witness, retaining every original trap.
    case = fixture.RecipeTests('test_exact_native_chain')
    # The legacy bundle supplies a text stage only; the source witness checks
    # its exact inverse and the same complete raw-unit digests in either mode.
    case.generated = Path(os.environ.get('AT1_GENERATED', wide_stage))
    case.elf, case.instrumenter, case.source_only = elf, recipe, True
    prefix, bodies = case.test_exact_native_chain()
    prefix = prefix[prefix.index('using namespace ps2;'):prefix.index('int main(')]
    # Original production seams from authenticated composed bodies, not substitutes.
    hooks = {}
    for name, sites in recipe.SITES.items():
        text = (final/name).read_text()
        for pc, _ in sites:
            anchor = f'L_{pc:08X}:\n'
            hooks[pc] = text[text.index(anchor)+len(anchor):].splitlines(True)[0]
    bodies = bodies.replace(' check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");\n', hooks[0x117e68])
    bodies = bodies.replace(' check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");\n', hooks[0x142704])
    for pc in (0x142338, 0x3132e8):
        bodies = bodies.replace(f'L_{pc:08X}:\n', f'L_{pc:08X}:\n'+hooks[pc], 1)
    start, end = bodies.index('void input_native(Cpu &c,'), bodies.index('void accept_native(Cpu &c,')
    bodies = bodies[:start]+fixture.wrap('input_native', fixture.part((final/'unit_0007.cpp').read_text(), 0x11e830, 0x11efbc))+bodies[end:]
    seams = ''.join(f'void seam_{pc:x}(Cpu &c){{{line}}}\n' for pc, line in hooks.items())
    source = tmp_path/'recipe-desktop.cpp'
    source.write_text(controlled_geometry('#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+
                      (ROOT/'tests/input/recipe_desktop_fixture.cpp').read_text().split('// REUSED FIXTURE HERE')[0]+prefix+bodies+seams+
                      (ROOT/'tests/input/recipe_desktop_fixture.cpp').read_text().split('// REUSED FIXTURE HERE')[1]))
    binary = tmp_path/'recipe-desktop'
    checked([cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-unused-parameter',
             '-Wno-unused-function', '-ffunction-sections', '-fdata-sections', '-pthread', *inc,
             '-DAT1_KERNEL_CPP="'+str(RUNTIME/'runtime/src/kernel.cpp')+'"', source,
             *ITEMS_KERNEL_SOURCES,
             '-Wl,--gc-sections', '-o', binary])
    assert 'recipe desktop kernel/coordinator PASS' in checked([binary, elf])
    for case in range(8):
        checked([binary, elf, case])






