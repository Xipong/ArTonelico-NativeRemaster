"""Actual retail list/formatter/packet differential for native HP/MP and Burst.

Only libc's bounded decimal conversion and hardware DMA endpoints are controlled;
all list, sprite, font, LRU, ALPHA, numeric writer and return bodies are real AOT.
The owned TIM2 fixture is synthetic and needs no private battle resources.
"""
from pathlib import Path
import os
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import native_ui_plan as ui
from native_compilation_fixture import assert_raw_mutations_rejected, compilation
from ui_source_oracle import ui_features, observer_prefix
from ui_retail_ranges import BATTLE_NUMBER_AOT, BATTLE_NUMBER_DATA


def test_battle_number_font_revisions(tmp_path):
    binary = tmp_path / 'battle-font'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-iquote', ROOT / 'tests/ui', '-O1',
                    '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'), '-I' + str(ROOT / 'upstream/runtime/core/runtime/include'),
                    str(ROOT / 'tests/ui/native_battle_numbers_font.cpp'), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True,
                   env={**os.environ, 'ASAN_OPTIONS': os.environ.get('ASAN_OPTIONS', 'detect_leaks=0')})


def sources(folder):
    return {f'unit_{n}.cpp': (folder / f'unit_{n}.cpp').read_text()
            for n in {n for n, *_ in BATTLE_NUMBER_AOT}|{'0001'}}


def test_battle_number_guards(raw_aot, tmp_path):
    raw = sources(raw_aot)
    image = ui.PROFILE.validate(Path(os.environ['AT1_ELF']).read_bytes())
    mutations=[]
    for unit, lo, _ in BATTLE_NUMBER_AOT:
        name = f'unit_{unit}.cpp'
        changed = dict(raw)
        changed[name] = changed[name].replace(f'L_{lo:08X}:\n', f'L_{lo:08X}:\n    c.budget -= 1;\n', 1)
        mutations.append((name,changed[name].encode()))
    assert_raw_mutations_rejected(tmp_path,mutations,raw=raw_aot)
    data = Path(os.environ['AT1_ELF']).read_bytes()
    for address, size, _ in BATTLE_NUMBER_DATA:
        changed = bytearray(data)
        changed[address - 0xff000 + size - 1] ^= 1
        with pytest.raises(ValueError, match='unsupported actual ELF'):
            ui.PROFILE.validate(bytes(changed))
    files, metadata = ui_features(raw_aot)
    assert metadata['hooks']['001163E4']['callee'] == 'ps2::ui_binding::numbers'
    assert 'ps2::ui_binding::numbers' in observer_prefix(0x1163e4, files, compilation('text',raw=raw_aot).original)


# Ranges are disjoint original basic blocks. The source guard above authenticates
# them in their full production unit. Unselected endpoints fail closed in the CPU
# fixture; they are not replacement implementations of guest renderer behavior.
RANGES = {
    '0001': [(0x10694c, 0x106a0c)],
    '0003': [(0x10d908, 0x10d980), (0x10e6b8, 0x10e79c), (0x10ecdc, 0x10ed04)],
    '0004': [(0x112afc, 0x112b9c), (0x113700, 0x113784)],
    '0005': [(0x1147e8, 0x114a90), (0x1163b0, 0x116420), (0x116588, 0x116690),
             (0x117648, 0x117864)],
    '0006': [(0x118240, 0x118250), (0x118b24, 0x118b98), (0x118fe4, 0x119088),
             (0x119978, 0x11a3e0), (0x11a870, 0x11a91c), (0x11b744, 0x11b8f0),
             (0x11b90c, 0x11baf0)],
    '00B4': [(0x3d25e8, 0x3d2680)],
    '00B5': [(0x3d4950, 0x3d49a8)],
}


def extracted(raw, prefix):
    result, targets = [], {}
    for unit, ranges in RANGES.items():
        source = raw[f'unit_{unit}.cpp']
        body = ''.join(source[source.index(f'L_{lo:08X}:\n'):source.index(f'L_{hi:08X}:\n')]
                       for lo, hi in ranges)
        # The production insertion is tested verbatim at its resumable label.
        if unit == '0005':
            body = body.replace('L_001163E4:\n', 'L_001163E4:\n    fixture_list_entry(c);\n    if (fixture_native) {\n' +
                                prefix + '    }\n', 1)
        labels = set(re.findall(r'^(L_[A-F0-9]+):', body, re.M))
        entries = [(int(entry), label) for entry, label in
                   re.findall(r'case (\d+)u: goto (L_[A-F0-9]+);', source) if label in labels]
        assert entries and len(entries) == len(set(entry for entry, _ in entries))
        for entry, label in entries:
            targets[int(label[2:], 16)] = (unit, entry)
        # Replace only the generated cross-unit dispatch plumbing. All original
        # local branches and packet/state writes below remain byte-for-byte.
        body, _ = re.subn(r'if \(t - 0x[0-9A-F]+u < 16384u\).*?\[\[clang::musttail\]\] return dispatch\(c, 0u, depth\);',
                         'return dispatch(c, 0u, depth);', body)
        missing = set(re.findall(r'goto (L_[A-F0-9]+);', body)) - labels
        dispatch = ''.join(f'case {entry}u: goto {label};\n' for entry, label in entries)
        interception = ''
        if unit == '0005': interception = 'if (entry==148 && fixture_widget(c)) return;\n'
        if unit == '00B5': interception = 'if (fixture_libc(c, entry)) return;\n'
        result.append(f'void unit_{unit}(Cpu&c,unsigned entry,unsigned depth){{\n' + interception +
                      'switch(entry){\n' + dispatch + f'default:bad_endpoint("{unit}",entry);}}\n' + body +
                      ''.join(f'{label}: bad_endpoint("branch",0x{label[2:]});\n' for label in sorted(missing)) + '}\n')
    declarations = ''.join(f'void unit_{unit}(Cpu&,unsigned,unsigned);\n' for unit in RANGES)
    declarations += 'void unit_008F(Cpu&,unsigned,unsigned); void unit_008B(Cpu&,unsigned,unsigned);\n'
    dispatcher = ('void dispatch(Cpu&c,unsigned,unsigned depth){switch(c.pc){\n'
        'case 0x33fa78:return unit_008F(c,253,depth);\n'
        'case 0x33dd00:return unit_008F(c,132,depth);\n'
        'case 0x33f840:return unit_008F(c,239,depth);\n'
        'case 0x32d808:return unit_008B(c,123,depth);\n' + ''.join(
        f'case 0x{pc:X}:return unit_{unit}(c,{entry},depth);\n' for pc,(unit,entry) in targets.items()) +
        'default:bad_endpoint("dispatch",c.pc);}}\n')
    return declarations + ''.join(result) + dispatcher


def test_native_battle_number_source(raw_aot, tmp_path):
    raw = sources(raw_aot)
    files, _ = ui_features(raw_aot)
    (tmp_path/'at1_ui_bindings.hpp').write_bytes(files['at1_ui_bindings.hpp'])
    prefix = observer_prefix(0x1163e4, files, compilation('text',raw=raw_aot).original)
    source = (ROOT / 'tests/ui/native_battle_numbers_source.cpp').read_text().replace('// GENERATED_BODIES', extracted(raw, prefix))
    cpp, binary = tmp_path / 'battle-source.cpp', tmp_path / 'battle-source'
    cpp.write_text(source)
    flags = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1' else []
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-iquote', ROOT / 'tests/ui', '-mavx2', '-O1', '-g',
                    *flags, '-I' + str(ROOT / 'upstream/runtime/runtime/src/render/gpu'), '-I' + str(ROOT / 'upstream/runtime/core/runtime/src/render/gpu'),
                    '-I' + str(ROOT / 'tests'), '-I' + str(tmp_path),
                    '-I' + str(ROOT / 'upstream/runtime/runtime/src'), '-I' + str(ROOT / 'upstream/runtime/core/runtime/src'),
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'), '-I' + str(ROOT / 'upstream/runtime/core/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/engine/include'), '-I' + str(ROOT / 'upstream/runtime/core/engine/include'),
                    str(cpp), str(ROOT / 'native/at1_widescreen.cpp'), '-o', str(binary)], check=True)
    subprocess.run([str(binary), os.environ['AT1_ELF']], check=True)
