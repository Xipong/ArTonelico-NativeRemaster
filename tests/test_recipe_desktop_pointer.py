"""Production kernel setter + coordinator + exact private AOT, CPU only.
Controlled renderer/scheduler endpoints, no game launch or user-data writes.
"""
from pathlib import Path
import hashlib
import importlib.util
import os
import re
import shutil
import subprocess
import sys
import pytest

ROOT = Path(__file__).resolve().parents[1]
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
RUNTIME = PRIVATE/'runtime-desktop-v2'
GENERATED = PRIVATE/'generated/retail-2f0a3fe2-text-ascii'
ELF = PRIVATE/'retail-files/SLPS_256.04'
sys.path.insert(0, str(ROOT/'tools'))
import instrument_recipe_pointer_units as recipe
import instrument_pointer_units as pointer
import instrument_dialogue_pointer_units as dialogue


def checked(args):
    p = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=120)
    assert p.returncode == 0, p.stdout+p.stderr
    return p.stdout


def test_recipe_composed_source_and_runtime(tmp_path):
    if not ELF.is_file() or not GENERATED.is_dir():
        pytest.skip('private exact-retail ELF/AOT unavailable')
    cxx = os.environ.get('CXX') or shutil.which('clang++')
    if not cxx:
        pytest.skip('existing Clang C++20 unavailable')
    first, second, final = [tmp_path/n for n in ('dialogue', 'desktop', 'recipe')]
    dialogue.instrument(GENERATED, first, ELF)
    pointer.instrument(first, second, ELF, desktop_modal=True)
    receipt = recipe.instrument(second, final, ELF, desktop_modal=True)
    assert receipt['desktop_modal'] and not receipt['original_setter_adapter_required']
    assert (final/'unit_0007.cpp').read_bytes() == (second/'unit_0007.cpp').read_bytes()
    for name, digest in receipt['output'].items():
        assert hashlib.sha256((final/name).read_bytes()).hexdigest() == digest
    for name in recipe.UNIT_SHA256:
        with pytest.raises(ValueError):
            recipe.transform_unit(name, (second/name).read_text()+'\n', desktop_modal=True)
        if name != 'unit_0007.cpp':  # deliberately unchanged shared read
            with pytest.raises(ValueError):
                recipe.transform_unit(name, (final/name).read_text(), desktop_modal=True)
    with pytest.raises(ValueError):
        recipe.instrument(final, tmp_path/'twice', ELF, desktop_modal=True)
    inc = ['-I'+str(ROOT/'native'), '-I'+str(RUNTIME/'runtime/include'), '-I'+str(RUNTIME/'host')]
    checked([cxx, '-std=c++20', '-fsyntax-only', *inc, '-I'+str(final),
             *[final/n for n in recipe.UNIT_SHA256]])
    # Reuse the existing private-source witness, retaining every original trap.
    spec = importlib.util.spec_from_file_location('recipe_fixture', ROOT/'tests/test_native_recipe_pointer.py')
    fixture = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(fixture)
    case = fixture.RecipeTests('test_exact_native_chain')
    case.elf, case.instrumenter, case.source_only = ELF, recipe, True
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
    source.write_text('#include "desktop_pointer.hpp"\n#include "at1_desktop_pointer.hpp"\n#include AT1_KERNEL_CPP\n#include "ps2/generated.hpp"\n#include <fstream>\n#include <iostream>\n#include <cstring>\n#include <vector>\n#include <thread>\n'+
                      (ROOT/'tests/recipe_desktop_fixture.cpp').read_text().split('// REUSED FIXTURE HERE')[0]+prefix+bodies+seams+
                      (ROOT/'tests/recipe_desktop_fixture.cpp').read_text().split('// REUSED FIXTURE HERE')[1])
    binary = tmp_path/'recipe-desktop'
    checked([cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-unused-parameter',
             '-Wno-unused-function', '-ffunction-sections', '-fdata-sections', '-pthread', *inc,
             '-DAT1_KERNEL_CPP="'+str(RUNTIME/'runtime/src/kernel.cpp')+'"', source,
             *[ROOT/'native'/(n+'.cpp') for n in ('at1_pointer', 'at1_pointer_runtime', 'at1_crafting_pointer',
                                                 'at1_dialogue_pointer', 'at1_recipe_pointer', 'at1_items_pointer','at1_items_categories','at1_items_confirmation','at1_items_target','at1_shop_pointer', 'at1_battle_pointer', 'at1_input_prompts', 'at1_desktop_pointer','at1_system_menu','at1_widescreen')],
             '-Wl,--gc-sections', '-o', binary])
    assert 'recipe desktop kernel/coordinator PASS' in checked([binary, ELF])






