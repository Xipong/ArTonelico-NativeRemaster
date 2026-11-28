"""Native element geometry vs. exact retail author; no draw consumer or GPU."""
import os
from pathlib import Path
import subprocess

import pytest
import rendering.effects.test_effect_hse_source as retail
from test_native_animation_timing import source_unit

ROOT = retail.ROOT
ENGINE = ROOT/'upstream/runtime/engine'


def run_geometry(tmp_path, *inputs):
    exe = tmp_path/'hse-geometry'
    flags = []
    if inputs:
        flags = ['-DAT1_HSE_GEOMETRY_AOT', '-I'+str(tmp_path),
                 '-I'+str(ROOT/'upstream/runtime/runtime/include'), '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/host')]
    subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I'+str(ENGINE/'include'),
                    *flags, str(ENGINE/'hse_geometry.cpp'), str(ROOT/'tests/rendering/effects/effect_hse_geometry_cpu.cpp'),
                    '-o', str(exe)], check=True)
    subprocess.run([exe, *inputs], check=True)


def test_hse_geometry_axis_and_atomic_refusal(tmp_path):
    run_geometry(tmp_path)


def test_hse_geometry_retail_author(tmp_path):
    generated = os.environ.get('AT1_SYSTEM_MENU_GENERATED', '')
    if not generated:
        pytest.skip('set AT1_SYSTEM_MENU_GENERATED to the exact retail AOT input')
    # Reuse the other test's archive, live route and retained slot verification;
    # no checked-in asset bytes or duplicate extraction contracts.
    retail.test_native_hse_effect_sources(tmp_path)
    gen = Path(generated)
    prefix = (ROOT/'tests/native_animation_timing.cpp').read_text().split('#include "animation_consumers.hpp"')[0]
    author = source_unit(gen/'unit_0009.cpp', '0009', 0x126328, 0x126f18,
                         '84146cc968f547e8851091b1697adcc284a2a2f18cd958e0ab82b770ccf78c3c')
    author = author.replace('void unit_0009(', 'void draw(', 1)
    for pc, rotated in ((0x126790, 'false'), (0x126abc, 'true')):
        label = f'L_{pc:08X}:\n'
        assert author.count(label) == 1
        author = author.replace(label, label+f'    draws.emplace_back(c.r[13].w[0], {rotated});\n')
    trig = source_unit(gen/'unit_00B2.cpp', '00B2', 0x3cae98, 0x3cb018,
                       'df4c8c80bb944abe2ae1a6a7b90b7f4fc9ee41cb51f75d1d32860128653da5a4')
    kernels = ((0x3cdec0, 0x3ce258, 'reduction', 'd497e16afc9d049aebd42c36905e17151dbf7bae3223eabd44a0c43da7f6c18d'),
               (0x3cf198, 0x3cf2e8, 'cosine', 'b6c0e169a680ff28814c281748e2e11e0ff29f141511e551de73e98a469c292e'),
               (0x3cfb08, 0x3cfc00, 'sine', '4c532e84d571ab565878998e9f10220b96bec73a29b7a2a58f74acaf77db392a'))
    helpers = ''.join(source_unit(gen/'unit_00B3.cpp', '00B3', start, end, sha)
                      .replace('void unit_00B3(Cpu&c,unsigned entry,unsigned depth)',
                               f'void {name}(Cpu&c,unsigned entry,[[maybe_unused]] unsigned depth)', 1)
                      for start, end, name, sha in kernels)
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
''' + author + trig + helpers + r'''
void unit_00B3(Cpu &c, unsigned entry, unsigned depth) {
    if (entry==171) reduction(c,entry,depth);
    else if (entry==327) cosine(c,entry,depth);
    else if (entry==362) sine(c,entry,depth);
    else throw std::runtime_error("outside tested source trig reduction");
}
}
''')
    elf = Path(os.environ['AT1_EFFECT_DATA'])/'boot.elf'
    run_geometry(tmp_path, elf, *(tmp_path/n for n in ('M21B_01WA.hse', 'M21B_05EX1.hse', 'slots.bin')))
