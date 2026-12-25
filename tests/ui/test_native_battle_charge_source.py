"""Retail charge lists share a center independent of the white Burst meter.

The real source list and call/return arithmetic are retained; its final widget
consumer records rows. No graphics transport, trace replay or saved GS state.
"""
from pathlib import Path
import os
from aot_slices import block
from native_fixture_build import NativeProgram, SECTIONS, SANITIZERS, run_native
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
from ui_source_oracle import wide_features, ui_features, observer_prefix
from native_compilation_fixture import compilation


def test_retail_battle_charge_source(raw_aot, tmp_path):
    elf = Path(os.environ['AT1_ELF'])
    _, transformed = wide_features(raw=raw_aot, elf=elf)
    caller = block(transformed['unit_0006.cpp'].decode(), 0x119060, 0x119088)
    loop = block(transformed['unit_0005.cpp'].decode(), 0x1163b0, 0x116420)
    anchor = 'L_001163E4:\n'
    assert loop.count(anchor) == 1
    native, _ = ui_features(raw=raw_aot, elf=elf)
    (tmp_path/'at1_ui_bindings.hpp').write_bytes(native['at1_ui_bindings.hpp'])
    prefix = observer_prefix(0x1163e4, native, compilation('text', raw=raw_aot, elf=elf).original)
    # The unrelated System page is an explicitly refused boundary for this list.
    loop = loop.replace(anchor, anchor + prefix, 1)
    source = tmp_path / 'charge-source.cpp'
    source.write_text(
        '#include "at1_widescreen.hpp"\n#include "at1_ui_bindings.hpp"\n'
        '#include "ps2/generated.hpp"\nusing namespace ps2;\n'
        'namespace ps2::at1_system_menu { int draw_native_list(Cpu&,const PageBinding&){return 0;} }\n'
        'void unit_0005(Cpu&,unsigned,unsigned);\nvoid record_charge_row(Cpu&);\n'
        f'void battle_charge_list(Cpu &c,unsigned depth) {{\n{caller}}}\n'
        f'void source_list(Cpu &c,unsigned depth) {{\n{loop}}}\n'
        'void unit_0005(Cpu &c,unsigned entry,unsigned depth) {\n'
        '  if(entry==136) {source_list(c,depth);return;}\n'
        '  if(entry==148) {record_charge_row(c);c.pc=c.r[31].w[0];return;}\n'
        '  throw std::runtime_error("unexpected source list entry");\n}\n')
    binary = NativeProgram(
        ('tests/ui/native_battle_charge_source.cpp', source, 'native/at1_widescreen.cpp'),
        includes=(tmp_path, 'upstream/runtime/runtime/include', 'native', 'upstream/runtime/engine/include'),
        flags=('-mavx2', '-O1', '-g', *SECTIONS, *SANITIZERS), link=('-Wl,--gc-sections',), compiler='g++',
    ).build(tmp_path / 'native-battle-charge-source')
    run_native(binary, elf, environment={'ASAN_OPTIONS': 'detect_leaks=0'},
               expect=('NATIVE_BATTLE_CHARGE_SOURCE PASS',))
