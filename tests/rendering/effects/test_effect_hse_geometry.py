"""Native element geometry vs. exact retail author; no draw consumer or GPU."""
import os
from pathlib import Path
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS, run_native

import pytest
import rendering.effects.test_effect_hse_source as retail
from test_native_animation_timing import source_unit

ROOT = retail.ROOT
ENGINE = ROOT/'upstream/runtime/engine'


def run_geometry(tmp_path, *inputs):
    exe = tmp_path/'hse-geometry'
    includes = (ENGINE/'include', tmp_path, ENGINE.parent/'runtime/include', ROOT/'native', ENGINE.parent/'host', ROOT/'tests')
    flags = ('-DAT1_HSE_GEOMETRY_AOT',) if inputs else ()
    NativeProgram((ENGINE.parent / 'core/engine/hse_geometry.cpp', Path(__file__).with_name('effect_hse_geometry_cpu.cpp')),
                  includes, ('-O1', *WARNINGS, *SANITIZERS, *flags), compiler='clang++').build(exe)
    run_native(exe, *inputs)


def test_hse_geometry_axis_and_atomic_refusal(tmp_path):
    run_geometry(tmp_path)


def test_hse_geometry_retail_author(tmp_path):
    generated = os.environ.get('AT1_SYSTEM_MENU_GENERATED', '')
    if not generated:
        pytest.skip('set AT1_SYSTEM_MENU_GENERATED to the exact retail AOT input')
    # Reuse the other test's archive, live route and retained slot verification;
    # no checked-in asset bytes or duplicate extraction contracts.
    assets = retail.extract_hse_effect_sources(tmp_path)
    gen = Path(generated)
    prefix = (ROOT/'tests/native_animation_timing.cpp').read_text().split('#include "animation_consumers.hpp"')[0]
    author = source_unit(gen/'unit_0009.cpp', '0009', 0x126328, 0x126f18,
                         'b02262af97cf07643e7e1d6f09a8c6caa762d9725a5cd424d4e130aac3949be9')
    author = author.replace('void unit_0009(', 'void draw(', 1)
    for pc, rotated in ((0x126790, 'false'), (0x126abc, 'true')):
        label = f'L_{pc:08X}:\n'
        assert author.count(label) == 1
        author = author.replace(label, label+f'    draws.emplace_back(c.r[13].w[0], {rotated});\n')
    from rendering.effects.test_effect_projected_hse import retail_trig_slices
    (tmp_path/'hse_geometry_author.hpp').write_text(prefix + r'''
#include <algorithm>
namespace gen {
std::vector<std::pair<std::uint32_t, bool>> draws;
void unit_00B2(Cpu &, unsigned, unsigned);
void unit_00B3(Cpu &, unsigned, unsigned);
void unit_0003(Cpu &c, unsigned entry, unsigned) {
    assert(entry==92 || entry==108 || entry==175 || entry==209 || entry==249);
    c.pc=c.r[31].w[0]; // No texture residency or graphics state in the CPU fixture.
}
void unit_0001(Cpu &, unsigned, unsigned) { throw std::runtime_error("unexpected writer flush"); }
''' + author + retail_trig_slices(gen) + '}\n')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    run_geometry(tmp_path, elf, *assets[:3])
