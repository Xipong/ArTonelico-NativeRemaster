"""Retail portrait and stone panel are separate ordered lists under one source root.

Runs pinned AOT to the ordinary list consumer. List expansion/GIF, raster and
loaded sprite state are not emulated here. No retail bytes are checked in.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
from io import BytesIO
import os
import re
import struct
import subprocess
from zipfile import ZipFile

import pytest  # pyright: ignore[reportMissingImports]

ROOT = Path(__file__).resolve().parents[2]
RT = ROOT / 'upstream/runtime/runtime'
ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
UNIT_SHA = '558487100037d16ad62720edff311d2019a7a3d303c5327199f9893178f27818'


def original_unit(text):
    spans = [(0x124e30, 0x124ef8), (0x1251c0, 0x125594), (0x1255f4, 0x125610),
             (0x125654, 0x1259b4)]
    blocks = '\nstd::abort();\n'.join(text[text.index(f'L_{lo:08X}:\n'):text.index(f'L_{hi:08X}:\n')]
                                        for lo, hi in spans)
    labels = set(re.findall(r'^(L_[0-9A-F]+):', blocks, re.M))
    assert set(re.findall(r'goto (L_[0-9A-F]+);', blocks)) <= labels
    entries = ''.join(f'case {idx}: goto {label};\n' for idx, label in
                      re.findall(r'^    case (\d+u): goto (L_[0-9A-F]+);$', text, re.M)
                      if label in labels)
    return ('void unit_0009(Cpu& c, unsigned entry, unsigned depth) { switch (entry) {\n'
            + entries + 'default: std::abort(); }\n' + blocks + '\nstd::abort();\n}\n')


def test_retail_portrait_panel_source(tmp_path):
    generated = os.environ.get('AT1_WIDE_GENERATED') or os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not generated or not elf.is_file():
        pytest.skip('set AT1_WIDE_GENERATED to the pinned text-stage AOT and supply retail AT1_ELF')
    assert generated
    unit = (Path(generated) / 'unit_0009.cpp').read_bytes()
    assert hashlib.sha256(unit).hexdigest() == UNIT_SHA
    assert hashlib.sha256(elf.read_bytes()).hexdigest() == ELF_SHA
    (tmp_path / 'portrait_panel_aot.inc').write_text(original_unit(unit.decode()))
    exe = tmp_path / 'portrait-panel'
    subprocess.run([os.environ.get('CXX', 'c++'), '-std=c++20', '-mavx2', '-O1', '-g',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I'+str(tmp_path), '-I'+str(RT/'include'),
                    str(ROOT/'tests/ui/native_portrait_panel_source.cpp'), '-o', str(exe)],
                   check=True, timeout=90)
    subprocess.run([str(exe), str(elf)], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_retail_portrait_panel_packets(tmp_path, monkeypatch):
    from test_native_packet_transport import production_transport_source

    prepared, generated = os.environ.get('AT1_WIDE_GENERATED'), os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not (prepared or generated) or not elf.is_file():
        pytest.skip('needs exact private ELF and text-stage AOT')
    monkeypatch.syspath_prepend(str(ROOT/'tools'))
    import instrument_widescreen_units as wide  # pyright: ignore[reportMissingImports]

    if prepared:
        folder = Path(prepared)
    else:
        assert generated
        import instrument_text_units as text  # pyright: ignore[reportMissingImports]
        raw, folder = Path(generated), tmp_path/'text-stage'
        text.instrument(raw, folder, elf, text.snapshot(raw, elf))
    files = wide.read_inputs(folder)
    wide.elf_binding(elf)
    wide.sites(files)
    transformed, _ = wide.composition_transform(files, apply=True)
    assert wide.composition_original('unit_0005.cpp', transformed['unit_0005.cpp'].decode()).encode() == files['unit_0005.cpp']
    ranges = {
        '0001': [(0x10694c,0x106a0c)], # the original capacity-triggered bank rotation
        '0004': [(0x1138b4,0x11395c), (0x11399c,0x113ae4), (0x113e98,0x113f54)],
        '0005': [(0x11449c,0x114a90),(0x1163b0,0x116420),(0x116588,0x1167fc)],
        '0006': [(0x118b58,0x118b98),(0x118fe0,0x119088)],
        '0022': [(0x18bb2c,0x18bb80)], # dialogue ordinary loop, through the real 18BB5C jal
        '0033': [(0x1cf5f0,0x1cf5f8)], # the actual world jal, not a planted saved return
    }
    owner = wide.PORTRAIT_INVOKE_UNIT
    raw = files[owner].decode()
    unit9 = wide.visibility_transform(raw, owner)
    assert wide.visibility_original(unit9, owner) == raw
    for _, method in wide.PORTRAIT_INVOKE_SITES:
        hook = f'    {wide.SESSION}.{method}(c);\n'
        for edit in ('', hook+hook, hook+'    // outside both seams\n'):
            with pytest.raises(ValueError):
                wide.visibility_original(unit9.replace(hook, edit, 1), owner)
    unit9 = unit9.replace(f'{wide.SESSION}.begin_portrait(c);',
                          f'if (fixture_begin()) {wide.SESSION}.begin_portrait(c);')
    unit9 = unit9.replace(f'{wide.SESSION}.finish_portrait(c);',
                          f'if (fixture_finish()) {wide.SESSION}.finish_portrait(c);')
    local = unit9[unit9.index('L_00124F34:\n'):unit9.index('L_001251C0:\n')]
    scaled = unit9[unit9.index('L_00125610:\n'):unit9.index('L_0012562C:\n')]
    unit9 = original_unit(unit9).replace('default:', 'case 57u: goto L_00124F34; case 93u: goto L_00125610; default:', 1)
    out = [unit9[:-2]+local+'\nstd::abort();\n'+scaled+'\nstd::abort();\n}\n']
    for unit, spans in ranges.items():
        name = f'unit_{unit}.cpp'
        text = transformed.get(name, files[name]).decode()
        body = ''.join(text[text.index(f'L_{lo:08X}:\n'):text.index(f'L_{hi:08X}:\n')]
                       + f'\nps2::bad("slice fallthrough at {hi:08X}");\n' for lo,hi in spans)
        if unit == '0005':
            old, = (line for line in body.splitlines() if 'entries_0005' in line)
            body = body.replace(old, '    c.pc=c.r[15].w[0];\n'
                                '    if(c.pc==0x116710u) goto L_00116710;\n'
                                '    if(c.pc==0x118b58u) return unit_0006(c,43u,depth);\n'
                                '    ps2::bad("foreign sprite dispatch");')
            for kind in (0, 3):
                hook = f'{wide.SESSION}.portrait_packet_store(c, {kind}u);'
                assert body.count(hook) == 1
                body = body.replace(hook, f'fixture_writer(c, {kind}u);')
        if unit in ('0022', '0033'):
            # Terminate only at the real root's return (or after its loop).
            end = spans[-1][1]
            body = body.replace(f'ps2::bad("slice fallthrough at {end:08X}");', f'c.pc=0x{end:x}; return;')
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        traps = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels
        regs = re.findall(r'^    case (\d+u): goto (L_[0-9A-F]+);$', text, re.M)
        entry = ('case 290u: ps2::bad("unexpected texture reload");' if unit=='0004' else '')
        out.append(f'void unit_{unit}(Cpu &c,unsigned entry,unsigned depth) {{switch(entry){{' + entry
                   + ''.join(f'case {i}:goto {label};' for i,label in regs if label in labels)
                   + f'default:ps2::bad("unselected {unit} entry");}}\n' + body
                   + '\nps2::bad("slice fallthrough");\n'
                   + ''.join(f'{label}:ps2::bad("unselected edge {label}");\n' for label in sorted(traps)) + '}\n')
    (tmp_path/'portrait_packet_aot.inc').write_text(''.join(out))
    transport = production_transport_source()
    marker = 'writes.emplace_back(reg,reg==15?0:value);'
    assert transport.count(marker) == 1
    transport = transport.replace('void write(unsigned reg,std::uint64_t value){',
                                  'unsigned portrait_kicks;\nvoid write(unsigned reg,std::uint64_t value){',1)
    transport = transport.replace(marker, marker + '''
  if(reg==5 && g_state.count==1 && (g_state.prim&7u)==6u){
    const auto *p=at1::hud_packets::active_portrait;
    if(p && (p->second.actual!=value || at1::hud_packets::active))
        throw std::runtime_error("portrait scope escaped to HUD or wrong kick");
    ++portrait_kicks;
  }''', 1)
    (tmp_path/'native_packet_transport_runtime.hpp').write_text(transport)
    binary = tmp_path/'portrait-packets'
    subprocess.run([os.environ.get('CXX','g++'), '-std=c++20', '-mavx2', '-O1', '-g', '-DPS2_GPU',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie', '-Wno-attributes',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    *['-I'+str(p) for p in (tmp_path, ROOT/'native', RT/'include', RT/'src', RT.parent/'engine/include')],
                    str(ROOT/'tests/ui/native_portrait_panel_packets.cpp'), str(ROOT/'native/at1_widescreen.cpp'),
                    '-o', str(binary)], check=True, timeout=110)
    subprocess.run([str(binary),str(elf)], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_retained_portrait_panel_pixels(monkeypatch):
    """Independently project original point-sampled panel tiles to two drawables."""
    archive = os.environ.get('AT1_PORTRAIT_QA_ARCHIVE')
    retail = os.environ.get('AT1_RPK')
    if not archive or not retail:
        pytest.skip('supply AT1_PORTRAIT_QA_ARCHIVE and retail AT1_RPK')
    assert archive and retail
    from PIL import Image  # pyright: ignore[reportMissingImports]
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    from artonelico_resources import read_elf_index, read_fp_index, decompress_lzr  # pyright: ignore[reportMissingImports]

    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf')).read_bytes()
    assert hashlib.sha256(elf).hexdigest() == ELF_SHA
    rpk = Path(retail)
    pack = next(r for r in read_elf_index(elf, rpk.stat().st_size) if r.name == 'fpack/map.fp')
    panel = []
    with rpk.open('rb') as file:
        for entry, suffix, h, digest in zip(
            read_fp_index(elf, 0x3febdc - 0xff000, 2, pack.size), ('', '2'), (256, 128),
            ('12734373680dfecbc9c390de3219039c0d18e1992e575ac4f7ab067345d175a4',
             'ab24206854e639a5615b5e455e62b806782951f83f08c3bb684a2707d6ce39a8'),
            strict=True,
        ):
            assert entry.name == f'res/TIM/map/AT_BUCBASE{suffix}.tim.lzr'
            file.seek(pack.offset + entry.offset)
            tim = decompress_lzr(file.read(entry.size))
            assert hashlib.sha256(tim).hexdigest() == digest
            assert struct.unpack_from('<II', tim) == (16, 8) # TIM1 CLUT + indexed4
            assert struct.unpack_from('<I4H', tim, 8) == (44, 0, 0, 16, 1)
            assert struct.unpack_from('<I4H', tim, 52) == (12+64*h, 0, 0, 32, h)
            palette = struct.unpack_from('<16H', tim, 20)
            indices = tim[64:]

            def sample(x, y, indices=indices, palette=palette):
                word = palette[(indices[64*y + x//2] >> (4*(x & 1))) & 15]
                return tuple((word >> k & 31)*8 for k in (0,5,10)), word >> 15

            assert sample(0,0) == ((56,48,48),1)
            assert all(sample(0,y)[1] == 1 for y in range(86)) # no hidden column before the edge
            panel.append(sample)

    # Raw GS #49–51 match the source list in the C++ fixture: X,Y,U,V and size.
    # #52 is a sculpted cap with transparent pixels; the fourth tile cannot
    # be compared as an opaque picture (nor can the overlaid text-frame rows).
    rects = ((0, 0,0,128,86,0), (128, 0,0,128,86,1), (256, 0,170,49,86,0))
    totals = []
    with ZipFile(archive) as z:
        for frame in (14824,14960):
            with Image.open(BytesIO(z.read(f'present_{frame}.png'))) as image:
                assert image.size == (1920,1080)
                pixels = image.convert('RGB')
                rgb = pixels.load()
                assert rgb is not None
                checked = 0
                for x,u,v,w,h,i in rects:
                    x0,x1 = (240+9*x/4, 240+9*(x+w)/4)
                    for px in range(round(x0), round(x1)):
                        tx = u + min(w-1,max(0,(4*px + 2 - int(4*x0) + 4)//9))
                        for py in range(1022,1080):
                            ty = v + min(h-1,max(0, ((2*py+1)*448 + 1080 - 2*362*1080)//2160))
                            color, stp = panel[i](tx,ty)
                            # On this draw TEXA TA0/TA1 are both 0x80. A
                            # nonzero source entry maps to full source opacity.
                            assert stp == 1 and rgb[px,py] == color, (frame,px,py)
                            checked += 1
                assert rgb[240,873] == (56,48,48) and rgb[239,873] != (56,48,48)
                totals.append(checked)
    assert totals == [39788,39788]