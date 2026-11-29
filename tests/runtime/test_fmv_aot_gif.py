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
    '0002': '14e4a1d45e66ec1df1aef4c3e7e66c874e1c5160f15ec4a9a070a81eac49acc5',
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
    import instrument_effect_asset_units as effects
    effects.authenticate_elf(raw)
    tim2_author=effects.instrument_tim2_submit(units['0002'])
    tim2_manager=effects.instrument_tim2_manager(units['0003'])
    sdk=units['008F']
    (_table,)=re.findall(r'^const std::uint16_t entries_008F\[4096\] = \{.*?^\};',sdk,re.M|re.S)
    sdk_slice=unit_slice(sdk,'0033E018','0033E200')+'\nstd::abort();\n'+unit_slice(sdk,'0033E340','0033E4C0')+'\nstd::abort();\n'
    cases=' '.join(case.strip() for case in re.findall(r'^ *case \d+u: goto L_(?:0033E018|0033E084|0033E0A4|0033E0B0|0033E0BC|0033E340);$',sdk,re.M))
    (_table_header,)=re.findall(r'^\s*const std::uint16_t entries_008F\[4096\]',_table,re.M)
    (tmp_path/'tim2_sdk_boundary.inc').write_text(
        _table+'\nvoid tim2_sdk(Cpu &c, unsigned entry, unsigned depth) {\ndispatch_entry:\nswitch(entry) { '+cases+
        ' default:std::abort(); }\n'+sdk_slice+'\n}\n'+
        ''.join(f'void {name}(Cpu &c,bool palette,unsigned depth) {{\n'
                f'if(palette) goto L_{clut};goto L_{image};\n'
                + unit_slice(unit,clut,clut_end)+'\nreturn;\n'
                + unit_slice(unit,image,image_end)+'\n}\n'
                for name,unit,clut,clut_end,image,image_end in (
                    ('tim2_publish',tim2_author,'0010A62C','0010A638','0010A6F4','0010A700'),
                    ('tim2_publish_stock',units['0002'],'0010A62C','0010A638','0010A6F4','0010A700'),
                    ('tim2_publish_manager',tim2_manager,'0010CEF4','0010CF14','0010CD4C','0010CD58'),
                    ('tim2_publish_manager_stock',units['0003'],'0010CEF4','0010CF14','0010CD4C','0010CD58'))))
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
    rpk = os.environ.get('AT1_RPK')
    if rpk:
        import artonelico_resources as resources
        import asset_registry as registry
        from resource_profile import load_profile

        pack_path = Path(rpk)
        roots = resources.read_elf_index(raw, pack_path.stat().st_size)
        tables = {row[1].name: row for row in registry.fp_tables(raw, roots, load_profile())}
        manager_sources = (
            ('fpack/status.fp', 2269, 9, 'res/TIM/status/MOYOU.tim.lzr', 0x1800000,
             '7eaf30ae3d296192b9a0adf68d9278405a4ffb0df2c34970fb1bd656ee741e2c',
             '046b83b7ab5c0be48bd006f1a45565870716172bd4939ca2553b8f3c34f5babf'),
            ('fpack/battle.fp', 2355, 11, 'res/TIM/battle/AT_BATTLE.tm2.lzr', 0x1810000,
             '2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e',
             '26ad39b9aec4b37b82a0bcdc2634e6e3a7bc44e8105af8e689f7af94b135469a'),
        )
        with pack_path.open('rb') as stream:
            for pack_name, root_expected, member_index, member_name, address, packed_sha, decoded_sha in manager_sources:
                root_index, pack, _, _, members = tables[pack_name]
                member = members[member_index]
                assert root_index == root_expected and member.name == member_name
                stream.seek(pack.offset + member.offset)
                extent = stream.read(member.size)
                assert hashlib.sha256(extent).hexdigest() == packed_sha
                texture = resources.decompress_lzr(extent, maximum_size=1 << 16)
                assert hashlib.sha256(texture).hexdigest() == decoded_sha
                chunks.extend((address+i, texture[i:i+64]) for i in range(0, len(texture), 64))
        chunks.extend((addr, elf.read(addr, size)) for addr, size in (
            (0x40f458, 12), (0x94bc60, 25), (0x49c370, 12), (0x951470, 29)))
    blob.write_bytes(b''.join(struct.pack('<II', addr, len(data)) + data for addr, data in chunks))
    exe = tmp_path / 'fmv-aot-gif'
    subprocess.run([os.environ.get('AT1_FMV_CXX', 'clang++'), '-std=c++20', '-O1', '-g', '-DPS2_GPU',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    *['-I'+str(p) for p in (tmp_path, RT/'include', RT/'src', ROOT/'native', RT.parent/'engine/include')],
                    str(ROOT/'tests/runtime/fmv_aot_gif.cpp'),
                    str(RT/'src/gs/gif.cpp'), str(RT/'src/dmac.cpp'), '-o', str(exe)], check=True, timeout=120)
    hashes=[]
    for mode in ('tim2-sdk-control','tim2-sdk-native','tim2-sdk-refused','tim2-sdk-masked','tim2-sdk-mid-mask'):
        result=subprocess.run([str(exe),str(blob),mode],capture_output=True,text=True,timeout=30)
        print(result.stdout+result.stderr)
        assert result.returncode==0
        hashes.append(re.findall(r'GIF state ([0-9a-f]+)',result.stdout))
    assert len(hashes[0])==1 and hashes[0]==hashes[1]==hashes[3]==hashes[4]
    if rpk:
        for variant in ('moyou', 'battle8', 'battle8h'):
            manager_hashes = {}
            for mode in ('control', 'native', 'masked', 'mid-mask', 'selector', 'owner', 'mixed-control', 'mixed-native'):
                result = subprocess.run([str(exe),str(blob),f'tim2-sdk-manager-{variant}-{mode}'],
                                        capture_output=True,text=True,timeout=30)
                print(result.stdout+result.stderr)
                assert result.returncode == 0
                manager_hashes[mode] = re.findall(r'GIF state ([0-9a-f]+)',result.stdout)
                assert len(manager_hashes[mode]) == 1
            assert len({tuple(v) for name,v in manager_hashes.items() if not name.startswith('mixed-')}) == 1
            assert manager_hashes['mixed-control'] == manager_hashes['mixed-native']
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
