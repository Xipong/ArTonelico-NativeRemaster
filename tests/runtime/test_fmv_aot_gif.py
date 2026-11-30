"""Opt-in retail AOT -> original GIF -> production GS bounded integration (no game launch)."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import re
import struct
import subprocess

import pytest

from test_movie_strip_sources import movie as retail


ROOT = Path(__file__).resolve().parents[2]
RT = ROOT / 'upstream/runtime/runtime'
sys.path.insert(0, str(ROOT/'tools'))
import instrument_fmv_units as fmv
import instrument_widescreen_units as wide

UNITS = {
    '0013': '793cd929ef03f316d8622248045afe0a0c3c2207938d8ccceaf859ec432820e2',
    '000D': '014759f42a844b1411b339f67d662afd51b8edc9cee649ff7a67ae793d24497e',
    '008F': '52d759c7dbeb77d99a95ad003109abb681addca819c889e8a5f6b2cea12a9c53',
    '0001': '06abfed48c662a9581a01357bb1438de9cd09e7cd3c10ece8559f9b9ef123883',
    '0003': '388d3bed0cf590d7bade1a6025fd7628878939064b85e02234017ca4eda6548b',
    '0004': 'a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909',
    '0026': '53106ecfb500faed7449154091949ea020188ee4150cb0fd4e0172d0f8a44651',
    '0090': 'e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f',
}


def unit_slice(text, begin, end):
    def site(pc):
        marker = f'\nL_{pc}:\n'
        assert text.count(marker) == 1
        return text.index(marker) + 1

    start, finish = site(begin), site(end)
    assert start < finish
    return text[start:finish]


def test_fmv_aot_to_gif(tmp_path):
    elf_path, aot_dir = os.environ.get('AT1_ELF'), os.environ.get('AT1_FMV_AOT')
    if not elf_path or not aot_dir:
        pytest.skip('set AT1_ELF and AT1_FMV_AOT to the pinned private retail inputs')
        return
    raw = Path(elf_path).read_bytes()
    assert len(raw) == retail.ELF_SIZE and retail.sha(raw) == retail.ELF_SHA
    elf = retail.ElfImage(raw, 0x2000000)
    units = {}
    for unit, sha in UNITS.items():
        code = (Path(aot_dir) / f'unit_{unit}.cpp').read_bytes()
        assert hashlib.sha256(code).hexdigest() == sha, f'unknown generated unit_{unit}.cpp'
        units[unit] = code.decode()

    # Execute the instrumentation's exact authentic source slots (not a
    # hand-written lookalike) and pin compatibility with the widescreen hook.
    original = units['0013']
    wide_unit = wide.INCLUDE + wide.model_visibility_stage(original.replace(
        wide.MOVIE_ANCHOR, wide.MOVIE_ANCHOR.replace('\n', '\n'+wide.MOVIE_CALL, 1), 1))
    combined = fmv.transform_unit(wide_unit.encode(), raw).decode()
    assert combined.count(wide.MOVIE_CALL) == 1 and fmv._slots(wide_unit) == combined.removeprefix(fmv.INCLUDE)
    with pytest.raises(ValueError):
        fmv.transform_unit((wide_unit+'// unrelated edit\n').encode(), raw)
    units['0013'] = fmv.transform_unit(original.encode(), raw).decode()

    # Exact original IMAGE chain writer, sprite writer, TEXFLUSH append and
    # packet-bank flush. No generated retail code or data is checked in.
    ranges = [
        ('0013', '0014D078', '0014D604', ('0014D078', '0014D230', '0014D3D0', '0014D5D8')),
        ('0001', '0010694C', '00106A0C', ('0010694C',)),
        ('0003', '0010DE48', '0010DED4', ('0010DE48',)),
        ('0004', '00111844', '001119F0', ('00111844',)),
        ('0090', '00342988', '00342CE0', ('00342988', '00342998', '003429A8', '00342A00',
                                          '00342A90', '00342B80', '00342B98', '00342BB0', '00342C80')),
    ]
    funcs = []
    for unit, start, end, entries in ranges:
        def dispatch(pc):
            switch_case, = re.findall(rf'^    case (\d+u): goto L_{pc};$', units[unit], re.M)
            return f'case {switch_case}: goto L_{pc};'

        body = unit_slice(units[unit], start, end)
        if unit == '0013':
            body = unit_slice(units[unit], '0014CE04', '0014CF30') + '\nstd::abort();\n' + body
            entries = ('0014CE04', *entries)
        funcs.append(f'void unit_{unit}(Cpu &c, unsigned entry, unsigned depth) {{\n'
                     f'switch(entry) {{ {" ".join(map(dispatch, entries))} '
                     + ('case 175u: bind_material(c); return; case 225u: stub_vm_draw_setup(c,0x19881c); return; ' if unit == '0003' else
                        'case 264u: stub_vm_draw_setup(c,0x1987f8); return; ' if unit == '0004' else
                        'case 314u: c.pc=c.r[31].w[0]; return; ' if unit == '0090' else '')
                     + 'default: std::abort(); }\n' + body + '\nstd::abort();\n}\n')
    funcs.append('void vm_poll(Cpu &c, unsigned depth) {\n' +
                 unit_slice(units['0026'], '001987E0', '00198848') + '\nstd::abort();\n}\n')
    funcs.append('void blocking_poll(Cpu &c, unsigned depth) {\n' +
                 unit_slice(units['0013'], '0014D02C', '0014D034') + '}\n')
    def sdk_source(unit, spans):
        raw = units[unit]
        cases = ' '.join(re.findall(rf'^    case \d+u: goto L_{a};$', raw, re.M)[0] for a, _ in spans)
        return 'switch(entry) { ' + cases + ' default: std::abort(); }\n' + '\nstd::abort();\n'.join(
            unit_slice(raw, a, b) for a, b in spans) + '\nstd::abort();\n'
    (tmp_path/'fmv_sdk_call.inc').write_text(sdk_source('000D', (('001351AC','0013520C'),)))
    (tmp_path/'fmv_sdk_dma.inc').write_text(sdk_source('008F', (('0033FA78','0033FAB0'),
        ('0033F350','0033F3C0'),('0033F448','0033F470'),('0033F7D8','0033F840'))))
    generated = tmp_path / 'fmv_bound_aot.inc'
    generated.write_text('\n'.join(funcs))

    blob = tmp_path / 'elf.bin'
    # Independent retail table (including two intentionally excluded inputs).
    # Copy each exact record and its NUL-terminated SFD key into a bounded RAM
    # fixture; tests do not derive the roster from the production allowlist.
    chunks = []
    for record in (20,21,22,23,24,*retail.MOVIES,102):
        addr = retail.TABLE + record * 20
        key_address = elf.u32(addr)
        chunks.extend(((addr, elf.read(addr, 20)), (key_address, elf.cstring(key_address, 64))))
    chunks.extend((a, elf.read(a, n)) for a, n in (
        (0xa77a74, 12), (0x94b530, 16), (0x94b2e0, 16), (0x9910e0, 16),
        (0xa63d50, 4), (0xa63d58, 4), (0xa63d9c, 4), (0xa63dbc, 4), (0xa63de0, 4)))
    blob.write_bytes(b''.join(struct.pack('<II', addr, len(data)) + data for addr, data in chunks))
    exe = tmp_path / 'fmv-aot-gif'
    subprocess.run([os.environ.get('AT1_FMV_CXX', 'clang++'), '-std=c++20', '-O1', '-g', '-DPS2_GPU',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    *['-I'+str(p) for p in (tmp_path, RT/'include', RT/'src', ROOT/'native', RT.parent/'engine/include')],
                    str(ROOT/'tests/runtime/fmv_aot_gif.cpp'),
                    str(RT/'src/gs/gif.cpp'), str(RT/'src/dmac.cpp'), '-o', str(exe)], check=True, timeout=120)
    for mode in ('player', 'original'):
        subprocess.run([str(exe), str(blob), mode], check=True, timeout=30)
    if os.environ.get('AT1_FMV_SUBTITLE_WITNESSES'):
        for mode in ('subtitles', 'subtitle-wrong-sfd', 'subtitle-no-manifest'):
            subprocess.run([str(exe), str(blob), mode, os.environ['AT1_FMV_SUBTITLE_WITNESSES'],
                            os.environ['AT1_FMV_SUBTITLE_SFD']], check=True, timeout=30)
    if os.environ.get('AT1_FMV_COMPOSED_WITNESSES'):
        movies = Path(os.environ['AT1_FMV_COMPOSED_MOVIES'])
        for folder in sorted(Path(os.environ['AT1_FMV_COMPOSED_WITNESSES']).iterdir()):
            record = int(folder.name)
            key = elf.cstring(elf.u32(retail.TABLE+record*20),64)[:-1].decode()
            sfd = movies.joinpath(*(part.upper() for part in key.split('/')[1:]))
            rows = json.loads((folder/'cuts.json').read_text(encoding='utf-8'))
            frames = sorted({int(n) for row in rows for n in row['opacity_samples']})
            subprocess.run([str(exe),str(blob),'subtitle-composed',str(folder),str(sfd),str(record),*map(str,frames)],
                           check=True,timeout=60)
