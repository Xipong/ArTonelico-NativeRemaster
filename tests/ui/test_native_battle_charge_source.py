"""Retail charge lists share a center independent of the white Burst meter.

The real source list and call/return arithmetic are retained; its final widget
consumer records rows. No graphics transport, trace replay or saved GS state.
"""
from pathlib import Path
import os
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_widescreen_units as wide
from ui_source_oracle import assert_wide_screen_preserves_source, ui_features, observer_prefix
from native_compilation_fixture import compilation


def test_retail_battle_charge_source(wide_stage, tmp_path):
    elf = Path(os.environ['AT1_ELF'])
    wide.elf_binding(elf)
    files = {name: (wide_stage / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    transformed, _ = wide.composition_transform(files, True)

    def body(unit, first, last):
        source = transformed[unit].decode()
        assert_wide_screen_preserves_source(unit,files[unit].decode(),source,wide)
        return source[source.index(f'L_{first:08X}:\n'):source.index(f'L_{last:08X}:\n')]

    caller = body('unit_0006.cpp', 0x119060, 0x119088)
    loop = body('unit_0005.cpp', 0x1163b0, 0x116420)
    anchor = 'L_001163E4:\n'
    assert loop.count(anchor) == 1
    native, _ = ui_features()
    (tmp_path/'at1_ui_bindings.hpp').write_bytes(native['at1_ui_bindings.hpp'])
    prefix = observer_prefix(0x1163e4, native, compilation('text').original)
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
    binary = tmp_path / 'native-battle-charge-source'
    result = subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-mavx2',
        '-O1', '-g', '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I'+str(tmp_path), '-I'+str(ROOT/'upstream/runtime/runtime/include'), '-I'+str(ROOT/'native'),
        '-I'+str(ROOT/'upstream/runtime/engine/include'),
        str(ROOT/'tests/ui/native_battle_charge_source.cpp'), str(source),
        str(ROOT/'native/at1_widescreen.cpp'), '-o', str(binary),
    ], capture_output=True, text=True, timeout=120)
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(binary), str(elf)], capture_output=True, text=True, timeout=30,
                            env=os.environ | {'ASAN_OPTIONS': 'detect_leaks=0'})
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'NATIVE_BATTLE_CHARGE_SOURCE PASS' in result.stdout
