"""Focused retail Recipe call-site/formatter/copy witness; no game or renderer.

Use AT1_ELF, AT1_GENERATED and AT1_RECIPE_CANDIDATE, or an explicit
AT1_PRIVATE_ROOT, with an isolated AGENT_OUT_DIR. The formatter/leaf is
unchanged retail AOT, not host printf.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

from retail_test_inputs import private_path

PROJECT = Path(__file__).resolve().parents[1]
from native_ui_text_build import ui_text_sources
from native_compilation_fixture import assert_raw_mutations_rejected, compilation
from ui_source_oracle import ui_features
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
GENERATED = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_GENERATED')
RECIPE = private_path('localization/ru-campaign/candidates/ui-recipe-messages.json', 'AT1_RECIPE_CANDIDATE')
PIN = {
    '0005': '9a2848145c3ce5a766ab0fc6b18d6bd14f182d6f7cb443402f7e7c10e92e25f4',
    '000F': '15586b873c1b12d4d7515cb0ae7996483cf4994493f41cc221d6788e951607a8',
    '000C': '172da3402d897b22691490a193d43bf106cb3dcefda70a4ab70ed78eddc54e23',
    '0022': 'c14c569f8649191b96e8641aa62e1b51cbaa2afe6dc6169a9a0eff02ec907660',
    '0006': '940eb5b431238624181d2ab3bac34b643b38fd1a474b9cd58eb9a223fa06cb63',
    '0087': '3e33041dc3e4d3ce27f19eb441a98eff2ad684684c156624373ba3ffffaba729',
    '0084': '9113bf170f8b93534fd72f8a55e5d45b560e98048bfed85524ad17945d8b51a9',
    '0085': '27e2c5530d7bb64f4bb935f5d6efd2036dd74a4a168ae4348668e73b4918ff9e',
    '0086': '95df26229bfa8e17f3ae639fdcd16c299eaafdfb666c463250014e2a247074a9',
    '0075': '5c97887a357af4fa91751d160db733100a556baea15117f2da4d6d87122c3cf6',
    '0076': '4483de60ca6e2f066348a5b295d00f4602796e6f2ad4bf40b9377fe429836b4c',
    '00B4': 'c37faa401c5d0f542c4197fb21b19a8483bc2ce76434e1bac1560cdbda463d29',
    '00B5': '6bef3e2f4b676fa80efca96b5f74b3e28807bd76c304d621a7b8cb14d9e48073',
    '00B6': '35327982d8901755317fee3d0ea27fac56f67f451646172c0acf0a2b7983a65d',
    '00B7': '39fd0b7ff184321130330d0e32fadd37c5ae57214ebf29cbdd703c2f842e712d',
}


def get_unit(unit, product):
    # Keep the original text/copy observers used by this witness; the other
    # consumers, including the independent font/cache oracle, stay raw.
    files = product.files if unit in ('000C', '000F', '0022') else product.original
    b = files[f'unit_{unit}.cpp']
    if hashlib.sha256(b).hexdigest() != PIN[unit]:
        raise ValueError(f'untested complete AOT unit: {unit}')
    return b.decode()


def part(source, lo, hi):
    start = f'L_{lo:08X}:\n'
    end = f'L_{hi:08X}:\n'
    if source.count(start) != 1 or source.count(end) != 1:
        raise ValueError('ambiguous AOT witness boundary')
    return source[source.index(start):source.index(end)]


def main():
    if ELF is None or GENERATED is None or RECIPE is None:
        raise SystemExit('set AT1_ELF, AT1_GENERATED and AT1_RECIPE_CANDIDATE, or AT1_PRIVATE_ROOT')
    sys.path.insert(0, str(PROJECT / 'tools'))
    import compile_native_ui_text as compiler  # pyright: ignore[reportMissingImports]

    out = Path(os.environ['AGENT_OUT_DIR'])
    elf = ELF.read_bytes()
    candidate = compiler.load_json(RECIPE)
    # Exercise the admission before promoting the private rows. No replacement
    # wording or mechanically derived target enters this fixture.
    candidate['records'] += candidate.pop('deferred_records', [])
    authored = compiler.load_json(PROJECT/'localization/ru-campaign/ui.targets.json')['targets']
    speaker_templates = [struct.unpack_from('<I', elf, 0x8bbfa8-0xff000+36*row+column)[0]-0xff000
                         for row in range(4) for column in (0, 28)]
    for off in (0x960ee8, 0x960ef8, 0x960f18, *speaker_templates):
        key = f'SLPS_256.04:ui/cstr/{off:08x}'
        raw = elf[off:elf.index(b'\0', off)+1]
        target = authored[key]
        assert hashlib.sha256(raw).hexdigest() == target['source_sha256']
        candidate['records'].append({'id': key, 'offset_hex': f'0x{off:08x}',
            'source_hex': raw.hex(), 'ja': raw[:-1].decode('cp932'),
            'ru': '%s'.join(target['parts'])})
    package, report = compiler.compile_package(elf, candidate)
    assert len(report['records']) == 18 and report['recipe_templates'] == 17
    pos = 44
    rows = {}
    pairs = compiler.font_pairs(elf)
    for row in candidate['records']:
        off, ns, nt, flags = compiler.ROW.unpack_from(package, pos)
        pos += compiler.ROW.size
        assert package[pos:pos+ns] == elf[off:off+ns] == bytes.fromhex(row['source_hex'])
        target = package[pos+ns:pos+ns+nt]
        assert target == compiler.lower(row['ru'], pairs)
        assert flags == row['ja'].count('%s')
        rows[off + 0xff000] = target
        pos += ns + nt
    assert pos == len(package)


    # Full retail EE TEXT range, not a raw scan through data/DVP sections.
    calls = {0x100000+i*4: op for i, (op,) in enumerate(struct.iter_unpack('<I', elf[0x1000:0x2e0560]))
             if op in (0x080f5a46, 0x0c0f5a46)}
    assert len(calls) == 120 and list(calls.values()).count(0x0c0f5a46) == 119
    assert calls[0x314514] == 0x0c0f5a46
    assert struct.unpack_from('<I', elf, 0x314518-0xff000)[0] == 0x24a5fa50
    print(f'AT1UI01 {len(rows)} rows/17 templates; '
          f'{len(calls)} retail .text direct edges; author package {report["package_sha256"]}', flush=True)

    admitted = compilation('text', raw=GENERATED, elf=ELF)
    sources = {u: get_unit(u, admitted) for u in PIN}
    emitted, _ = ui_features(raw=GENERATED, elf=ELF)
    # Original staged branch resumes only at the real window-call return. A
    # single observation after its delay slot records the untouched operand.
    patched = emitted['unit_0085.cpp'].decode()
    missing = emitted['unit_0084.cpp'].decode()
    crafting = emitted['unit_0087.cpp'].decode()
    mutations = []
    for name, old, new in (('unit_0085.cpp', b' - 1456u);', b' - 1455u);'),
                           ('unit_0087.cpp', b'c.r[18].w[0] + 1100u', b'c.r[18].w[0] + 1101u')):
        stock = admitted.original[name]
        changed = stock.replace(old, new, 1)
        assert changed != stock
        mutations.append((name, changed))
    with tempfile.TemporaryDirectory(dir=out) as directory:
        assert_raw_mutations_rejected(Path(directory), mutations, raw=GENERATED, elf=ELF)
    announce = part(patched, 0x3144e0, 0x314554)
    finish = '    c.r[4].d[0] = 0ull | 59808ull;'
    if finish not in announce:
        raise ValueError('Recipe final continuation drift')
    announce = announce[:announce.index(finish)] + '    return;\n'
    direct = part(sources['0085'], 0x315648, 0x315678)
    resolver = part(sources['0075'], 0x2d7768, 0x2d7ba8)

    pieces = ['namespace gen { using namespace ps2;\n']
    dialog = sources['000F']
    pieces.append('void unit_000F(Cpu &c, unsigned entry, unsigned depth) {\n'
                  'if(entry==346)goto L_0013F3C0;if(entry==304)goto L_0013ED88;if(entry==124)goto L_0013CC38;\n'
                  'if(entry==123)goto L_0013CC18;if(entry==357)goto L_0013F4E0;if(entry==352)goto L_0013F444;\n'
                  'if(entry==355)goto L_0013F4C0;\n'
                  'if(entry==245){c.pc=c.r[31].w[0];return;} // unrelated popup clear\n'
                  'throw std::runtime_error("unselected dialogue entry");\n'
                  + part(dialog, 0x13cc18, 0x13cdb8)
                  + part(dialog, 0x13f3c0, 0x13f3e4)
                  + part(dialog, 0x13f444, 0x13f4e0)
                  + part(dialog, 0x13f4e0, 0x13f504)
                  + part(dialog, 0x13ed88, 0x13edf8)
                  + 'L_0013EDF8: prepare_popup(c);\n'  # controlled slot geometry, not a simulated layout
                  + part(dialog, 0x13f2c8, 0x13f2e8)
                  + 'L_0013F2E8: post_copy(c);\n'
                  + part(dialog, 0x13f300, 0x13f330) + '}\n')
    pieces.append('void recipe_announce(Cpu &c, unsigned depth) {\n' + announce + '}\n')
    pieces.append('void recipe_direct(Cpu &c, unsigned depth) {\n' + direct + 'L_00315678: return;\n}\n')
    for symbol, start, stop, end in (('title', 0x3145b8, 0x3145ec, 0x314604),
                                     ('title119', 0x3167c8, 0x3167fc, 0x316818)):
        finish = part(patched, stop, end).split('    st32((c.r[15].w[0] + 32376u), c.r[16].w[0]);\n')[0]
        pieces.append(f'void recipe_{symbol}(Cpu &c,unsigned depth) {{\n' + part(patched,start,stop) + finish +
                      '    st32((c.r[15].w[0] + 32376u), c.r[16].w[0]);\n    return;\n}\n')
    for i, (begin, end) in enumerate(((0x31eba0, 0x31ebf0), (0x31f464, 0x31f4a4),
                                     (0x31fdc0, 0x31fdf4))):
        capture = part(crafting, begin, end)
        store = '    st32((c.r[16].w[0] + 120u), c.r[17].w[0]);\n'
        assert capture.count(store) == 1
        pieces.append(f'void recipe_craft_{i}(Cpu &c, unsigned depth) {{\n'
                      + capture[:capture.index(store)+len(store)] + '}\n')
    widgets = sources['0005']
    pieces.append('void unit_0005(Cpu &c,unsigned entry,unsigned depth) {\n'
                  'if(entry==146)goto L_00116510;throw std::runtime_error("unexpected widget call");\n' +
                  part(widgets,0x116510,0x116588) + '}\n')
    pieces.append('void recipe_widget(Cpu &c,unsigned,unsigned depth) {\n' + part(widgets,0x11724c,0x117358) +
                  part(widgets,0x117638,0x117640) + 'L_00117640: return;\n}\n')
    # Begin before the real amount/count writers and result branch selection;
    # stop at the original modal completion, before unrelated recipe mutation.
    for name, lo, stop in (('mix', 0x314fa0, 0x315128), ('mix119', 0x31706c, 0x3171f4),
                           ('rename', 0x3157dc, 0x315834)):
        pieces.append(f'void recipe_{name}(Cpu &c, unsigned depth) {{\n' + part(patched, lo, stop) +
                      f'L_{stop:08X}: ps2::at1_ui_text::observe(c, 0x{stop:08X}u); return;\n}}\n')
    for name, source, lo, call, stop in (('missing', missing, 0x313bd4, 0x313c10, 0x313c28),
                                         ('made', patched, 0x315170, 0x3151c8, 0x3151e0)):
        producer = part(source, lo, stop)
        assert f'ps2::at1_ui_text::observe(c, 0x{call:08X}u)' in producer
        retire = source.split(f'L_{stop:08X}:\n', 1)[1].splitlines()[0]
        assert f'ps2::at1_ui_text::observe(c, 0x{stop:08X}u)' in retire
        pieces.append(f'void recipe_{name}(Cpu &c, unsigned depth) {{\n' + producer + retire + '\n}\n')
    pieces.append('void unit_0087(Cpu &c,unsigned entry,unsigned depth) {\n'
                  'if(entry==372){set32(c.r[2],static_cast<unsigned>(-312));c.pc=c.r[31].w[0];return;}\n'
                  'if(entry!=370)throw std::runtime_error("unexpected inventory entry");\n'
                  + part(sources['0087'], 0x31fcf8, 0x31fd0c) + '}\n')
    pieces.append('void unit_0085(Cpu &c,unsigned entry,unsigned depth) {\n'
                  'if(entry==entries_0085[(0x315968-0x314000)/4])goto L_00315968;\n'
                  'if(entry!=entries_0085[(0x315b3c-0x314000)/4])throw std::runtime_error("unexpected callback");\n'
                  + part(patched, 0x315b3c, 0x315b8c) + part(patched, 0x315968, 0x3159a4) + '}\n')
    for u, spans in {'0085': (), '0076': ((0x2d81e4, 0x2d84b0), (0x2d9204, 0x2d924c)),
                     '0086': ((0x31acfc, 0x31ad3c),), '000C': ((0x130650, 0x1307e4), (0x1307e4, 0x1308b4),
                                                              (0x131a8c, 0x131b38)),
                     '0022': ((0x18895c, 0x188ab0),)}.items():
        stock_unit = sources[u]
        table = re.search(rf'const std::uint16_t entries_{u}\[4096\] = \{{.*?\n\}};', stock_unit, re.S)
        assert table
        pieces.append(table[0])
        if not spans:
            continue
        body = ''.join(part(stock_unit, lo, hi) for lo, hi in spans)
        if u == '000C':
            body += (part(stock_unit, 0x13233c, 0x132378).replace('L_0013233C:\n', 'L_0013233C:\n'
                    '    if(ps2::at1_ui_text::observe(c,0x13233c))return;\n') +
                    'L_00132378: goto L_001324FC;\n' +
                    part(stock_unit, 0x1324fc, 0x132510).replace('L_001324FC:\n', 'L_001324FC:\n'
                    '    if(ps2::at1_ui_text::observe(c,0x1324fc))return;\n'))
            body += 'L_00131318:\n    capture_draw_bytes(c); return;\n'  # actual pointer read; rendering is outside fixture
        pieces.append(f'void unit_{u}(Cpu &c,unsigned entry,unsigned depth) {{\ndispatch_entry:\nswitch(entry){{\n' +
                      ''.join(f'case {n}u: goto {label};\n' for n, label in
                              re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', stock_unit) if f'{label}:\n' in body) +
                      f'default: throw std::runtime_error("omitted fixture entry {u}: "+std::to_string(entry));}}\n' + body + '}\n')
    pieces.append('void unit_0075(Cpu &c, unsigned entry, unsigned depth) {\n'
                  'dispatch_entry:\n switch(entry){\n' + ''.join(f'case {n}u: goto {l};\n' for n,l in re.findall(
        r'case (\d+)u: goto (L_[0-9A-F]+);', sources['0075']) if f'{l}:\n' in resolver) +
        'default: throw std::runtime_error("unselected resolver entry"); }\n' + resolver + '}\n')
    entries = re.search(r'const std::uint16_t entries_0075\[4096\] = \{.*?\n\};', sources['0075'], re.S)
    if entries is None:
        raise ValueError('original resolver dispatch table missing')
    pieces.append(entries[0])
    pieces.append('}\n')
    selected_names = {}
    selected_rows = []
    for src in RECIPE.parent.glob('ui-items-*.json'):
        for row in json.loads(src.read_text())['records']:
            a = int(row['offset_hex'], 16) + 0xff000
            if a in (0x9bde70, 0x9be878, 0x9bfb40):
                raw = bytes.fromhex(row['source_hex'])
                assert raw == elf[a-0xff000:a-0xff000+len(raw)] and a not in selected_names
                selected_names[a] = compiler.lower(row['ru'], pairs)
                selected_rows.append(row)
    assert set(selected_names) == {0x9bde70, 0x9be878, 0x9bfb40}, 'three authored exact Items name rows required'
    for item in (145, 165):
        a = struct.unpack_from('<I', elf, 0x70f088-0xff000+(item-119)*64)[0]
        off = a-0xff000
        key = f'SLPS_256.04:ui/cstr/{off:08x}'
        raw = elf[off:elf.index(b'\0', off)+1]
        assert hashlib.sha256(raw).hexdigest() == authored[key]['source_sha256']
        ru, = authored[key]['parts']
        selected_names[a] = compiler.lower(ru, pairs)
        selected_rows.append({'id': key, 'offset_hex': f'0x{off:08x}', 'source_hex': raw.hex(),
                              'ja': raw[:-1].decode('cp932'), 'ru': ru})
    for a, b in {**rows, **selected_names}.items():
        pieces.append(f'const unsigned char target_{a:x}[]={{' + ','.join(map(str,b)) + '};\n')
    witness, _ = compiler.compile_package(elf, {**candidate, 'records': candidate['records'] + selected_rows})
    package_path = out/'recipe-source.at1ui'
    package_path.write_bytes(witness)
    extracted = out / 'recipe_exact_slices.inc'
    extracted.write_text(''.join(pieces))
    fixture = PROJECT / 'tests/recipe_format_source_cpu.cpp'
    stubs = out / 'recipe_omitted_units.cpp'
    formatter_units = ('00B4', '00B5', '00B6', '00B7')
    refs = set(re.findall(r'unit_([0-9A-F]{4})\(c', ''.join(sources[u] for u in formatter_units) + ''.join(pieces)))
    refs -= {'000F', '0005', '0009', '0075', '0076', '0085', '0086', '000C', '0022', '0001', '0087', *formatter_units}
    stubs.write_text('#include "units.hpp"\n#include <stdexcept>\nnamespace gen {\n'+''.join(
        f'void unit_{u}(ps2::Cpu &,unsigned,unsigned){{throw std::runtime_error("omitted AOT unit {u}");}}\n' for u in sorted(refs)) + '}\n')
    cxx = os.environ.get('CXX') or shutil.which('clang++')
    assert cxx, 'Clang C++20 required for original AOT musttail'
    exe = out / 'recipe-format'
    core_sources = ('at1_font_raster.cpp','at1_name_text.cpp','at1_story_controls.cpp')
    subprocess.run([cxx, '-std=c++20', '-O0', '-ferror-limit=4', '-I'+str(GENERATED), '-I'+str(out),
                    '-I'+str(PROJECT/'upstream/runtime/runtime/include'), '-I'+str(PROJECT/'upstream/runtime/core/runtime/include'), '-I'+str(PROJECT/'native'), str(fixture), str(stubs),
                    *(str(PROJECT/'native'/s) for s in core_sources), *ui_text_sources(PROJECT),
                    *(str(GENERATED/f'unit_{u}.cpp') for u in formatter_units),
                    *(['-lgdi32'] if os.name == 'nt' else []), '-o', str(exe)], check=True)
    subprocess.run([str(exe), str(ELF), str(package_path)], check=True)


def test_recipe_format_source():
    import pytest

    if ELF is None or GENERATED is None or RECIPE is None:
        pytest.skip('requires AT1_ELF, AT1_GENERATED and AT1_RECIPE_CANDIDATE, or AT1_PRIVATE_ROOT')
    required = (ELF, RECIPE, GENERATED / 'units.hpp',
                *(GENERATED / f'unit_{unit}.cpp' for unit in PIN))
    missing = [str(path) for path in required if not path.is_file()]
    if missing:
        pytest.skip('private authored Recipe catalog / pinned retail AOT unavailable: ' + ', '.join(missing))
    # Execute the original formatter/call-site witness with its independent
    # hash, package and runtime assertions once the authored inputs exist.
    main()


if __name__ == '__main__':
    main()
