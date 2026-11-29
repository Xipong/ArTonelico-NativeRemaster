"""Pinned paired AOT -> actual DMA, GIF, queue and GS (no WGPU or installed PLAYER)."""
import hashlib
import os
from pathlib import Path
import re
import subprocess

import pytest

from test_title_backdrop import ROOT, menu, retail

R = ROOT / 'upstream/runtime/runtime'

PRIVATE = ROOT.parents[1] / 'builds/ArTonelicoNative/private'


def source(obj):
    aot = Path(os.environ.get('AT1_TITLE_AOT', ROOT.parents[1] / 'builds/ArTonelicoNative/private/generated/retail-2f0a3fe2-text-ascii'))
    elf_path = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    elf_bytes = elf_path.read_bytes()
    assert hashlib.sha256(elf_bytes).hexdigest() == menu.ELF_SHA256
    elf = retail.Source(elf_bytes)
    specs = (
        ('000D', menu.UNIT_SHA256['unit_000D.cpp'], [('00134590','001348D0'), ('00134C34','00134CD0'), ('00134D30','0013520C')],
         '00134590 001345E8 00134C34 00134D30 00134D6C 00134DE8 00135040 00135098 001350D4 001350EC 00135120 00135158 00135184 001351AC',
         'case 83u: std::abort();'),
        ('0001','06abfed48c662a9581a01357bb1438de9cd09e7cd3c10ece8559f9b9ef123883', [('0010694C','00106A0C')], '0010694C',''),
        ('0003','388d3bed0cf590d7bade1a6025fd7628878939064b85e02234017ca4eda6548b', [('0010DE48','0010DED4')], '0010DE48',
         'case 175u: case 203u: case 245u: case 249u: c.pc=c.r[31].w[0]; return;'),
        ('0004','a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909',
         [('00111844','001119F0')], '00111844',''),
    )
    funcs = []
    for unit, digest, spans, entries, leaves in specs:
        raw = (aot / f'unit_{unit}.cpp').read_bytes()
        assert hashlib.sha256(raw).hexdigest() == digest, unit
        text = raw.decode()
        bodies = [text[text.index(f'\nL_{a}:\n'):text.index(f'\nL_{b}:\n')] for a,b in spans]
        cases = []
        for label in entries.split():
            match = re.search(rf'^    case \d+u: goto L_{label};$', text, re.M)
            assert match, label
            cases.append(match[0])
        body = f'\nrequire(false,"{unit} unexpected source fallthrough");\n'.join(bodies)
        invalid = f'throw std::runtime_error("{unit} unexpected entry " + std::to_string(entry))'
        funcs.append(f'void unit_{unit}(Cpu &c,unsigned entry,unsigned depth) {{\n'
                     f'switch(entry) {{ {" ".join(cases)} {leaves} default: {invalid}; }}\n{body}\nrequire(false,"{unit} end of slice");\n}}')
    (obj/'retail_pair.inc').write_text('\n'.join(funcs))
    desc = []
    for row in retail.descriptors(elf)[0]:
        d = int(row['descriptor'], 16)
        for off,key in [(16,'uv0_12_4'),(32,'xy0_12_4'),(48,'uv1_12_4'),(64,'xy1_12_4')]:
            desc.extend(f'st32({d+off+i*4}, {int(v)}u);' for i,v in enumerate(row[key]))
        desc.append(f'st32({d+80},1u);')
    (obj/'retail_pair_desc.inc').write_text('\n'.join(desc))
    tpl = obj/'retail_pair_templates.bin'
    tpl.write_bytes(b''.join(elf.read(addr,16) for addr in (0x94b2e0,0x94b300,0x94b530)))
    return tpl


def test_paired_aot_path3_order(tmp_path, monkeypatch):
    aot = Path(os.environ.get('AT1_TITLE_AOT', PRIVATE / 'generated/retail-2f0a3fe2-text-ascii'))
    elf = Path(os.environ.get('AT1_ELF', PRIVATE / 'game-data/retail-2f0a3fe2-components/boot.elf'))
    if not (aot / 'unit_000D.cpp').is_file() or not elf.is_file():
        pytest.skip('requires the pinned retail AT1_TITLE_AOT and AT1_ELF')
    monkeypatch.setenv('AT1_TITLE_AOT', str(aot))
    monkeypatch.setenv('AT1_ELF', str(elf))
    template = source(tmp_path)
    image = retail.Source(elf.read_bytes())  # source() already pinned the ELF and full units
    with template.open('ab') as f:
        for addr in (0x94b360, 0x94b370, 0x94b1e0):
            f.write(image.read(addr, 16))
        f.write(image.read(0xa76bd8, 16))  # 10694C: CPU scratch cursors, then GIF DMA MADR aliases
    units = tmp_path / 'retail_pair.inc'
    text = units.read_text()
    def case(raw, label):
        match = re.search(rf'^    case \d+u: goto L_{label};$', raw, re.M)
        assert match, label
        return match[0]
    # source() pinned these complete units. Include the real dispatcher entries
    # used after a nested texture-use yield, not test-created goto shortcuts.
    for unit, anchor, labels in (
        ('000D', 'case 83u:', ('00134724', '00134788', '00134CA0')),
        ('0004', 'case 119u:', ('001118A0',)),
    ):
        raw = (aot / f'unit_{unit}.cpp').read_text()
        cases = [case(raw, label) for label in labels]
        text = text.replace(anchor, '\n' + '\n'.join(cases) + '\n    ' + anchor, 1)
    text = menu.bind_new_game_pair(text)
    # Execute the actual texture-use loop, the original scratch packet setup,
    # and the final TEXA restore, rather than stub their guest returns.
    raw = (aot / 'unit_0003.cpp').read_text()
    spans = (('0010D908', '0010D980'), ('0010DF5C', '0010E02C'), ('0010E6B8', '0010E79C'),
             ('0010E79C', '0010E8F8'), ('0010EC9C', '0010ECBC'), ('0010ECDC', '0010ED04'))
    def region(text, a, b):
        return text[text.index(f'\nL_{a}:\n'):text.index(f'\nL_{b}:\n')]
    cases = [case(raw, a) for a, _ in spans] + [case(raw, a) for a in ('0010D928', '0010D954', '0010D974')]
    text = text.replace('case 175u: case 203u: case 245u: case 249u:', ' '.join(cases))
    text = text.replace('\nL_0010DE48:\n', '\n'.join(region(raw, a, b) + '\nrequire(false,"setup fallthrough");\n' for a, b in spans)
                        + '\nL_0010DE48:\n', 1)
    units.write_text(text)
    sdk = (aot / 'unit_008F.cpp').read_bytes()
    assert hashlib.sha256(sdk).hexdigest() == '52d759c7dbeb77d99a95ad003109abb681addca819c889e8a5f6b2cea12a9c53'
    raw = menu.bind_old_band_dma(menu.bind_new_game_transition('unit_008F.cpp', sdk.decode()))
    waits = (('0033FA78', '0033FAB0'), ('0033F350', '0033F3C0'),
             ('0033F448', '0033F470'), ('0033F840', '0033F8B8'))
    (tmp_path/'retail_pair_dma_wait.inc').write_text(
        'switch(entry) { ' + ' '.join(case(raw, a) for a, _ in waits) + ' default: std::abort(); }\n'
        + '\n'.join(region(raw, a, b) + '\nstd::abort();\n' for a, b in waits))
    exe = tmp_path / 'pair-order'
    sources = [ROOT/'tests/new_game_pair_order_cpu.cpp', *(R/'src'/p for p in ('gs/gif.cpp', 'gs/queue.cpp', 'dmac.cpp'))]
    subprocess.run([os.environ.get('CXX','clang++'), '-std=c++20', '-O1', '-ffunction-sections', '-fdata-sections',
                    '-Wl,--gc-sections', '-pthread', *['-I'+str(p) for p in (R/'include', R/'src', R.parent/'engine/include', ROOT/'native', tmp_path)],
                    '-DPS2_GPU', *sources, '-o', exe], check=True, timeout=120)
    subprocess.run([exe, template], check=True, timeout=30)
    base = {k:v for k,v in os.environ.items() if k != 'AT1_NEW_GAME_FIRST_NATIVE_BAND'}
    subprocess.run([exe, template, 'linked-band'], env=base, check=True, timeout=30)
    for mode in ('scratch', 'clustered'):
        subprocess.run([exe, template, mode], env={**os.environ,
                        'AT1_NEW_GAME_FIRST_NATIVE_BAND':'0'}, check=True, timeout=30)
