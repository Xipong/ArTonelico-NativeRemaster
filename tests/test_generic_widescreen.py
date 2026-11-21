"""Source-bound generic-list geometry, optional private retail input; no game build."""
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile
import struct

ROOT = Path(__file__).resolve().parents[1]

def main():
    elf = Path(os.environ['AT1_RETAIL_ELF'])
    raw = elf.read_bytes()
    assert hashlib.sha256(raw).hexdigest() == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    def word(addr): return struct.unpack_from('<I', raw, addr-0xff000)[0]
    def half(addr): return struct.unpack_from('<H', raw, addr-0xff000)[0]
    for mode,base,stride in ((3,0x4207b0,4),(4,0x41f070,5)):
        assert half(base+12)==14 and word(base)==0x411020
        for row in range(10):
            assert half(base+(8+row*stride)*48+12)==0
            assert half(base+(7+row*stride)*48+12)==20
            if mode==4: assert half(base+(9+row*stride)*48+12)==20
    import importlib.util, sys
    sys.path.insert(0,str(ROOT/'tools'))
    import instrument_widescreen_units as wide
    import instrument_ui_text_units as ui
    generated=Path(os.environ['AT1_GENERATED_DIR'])
    files={name:(generated/name).read_bytes() for name in wide.COMPOSITION_UNITS}
    for addr,value in wide.WORDS.items(): assert word(addr)==value
    assert word(0x97034c+4)==0x11b9e8 # alignment 1 -> right-aligned wrapper
    source=files['unit_0005.cpp'].decode()
    init=source[source.index('L_00117648:'):source.index('L_001176C8:')]
    assert 'set32(c.r[14], 0u + 1u);' in init
    assert 'st16((c.r[29].w[0] + 1444u), static_cast<std::uint16_t>(c.r[14].w[0]));' in init
    # No intervening r14 assignment after its constant: parameter+20 is 1, not 0.
    tail=init.split('set32(c.r[14], 0u + 1u);',1)[1]
    assert 'set32(c.r[14],' not in tail and 'c.r[14].d[0] =' not in tail
    out,hooks=wide.composition_transform(files,True)
    # The original 20 PCs plus the newer battle HUD, visibility, encounter
    # and portrait seams. An added hook cannot mask a missing original hook.
    assert hooks.keys() == set(
        '0010F784 0010F7BC 001149AC 00114A00 00114E98 00114F14 00115C58 00115C8C '
        '0011A110 00131E28 00131ED8 0011A1B0 00120C90 00120C98 001329B4 001329C8 '
        '0014D554 00114490 001146EC 0011471C '
        '00120590 001205C0 001209C8 001209D0 0014FCEC 00150118 00150194 001502B0 '
        '00150304 001503B8 00150438 001504F4 00114914 0011660C 00118B58 001CAD50 001CADB4'.split())
    # Observer hashes authenticate only known wrappers; never strip actual stores.
    observed=ui.instrument_native_list(out['unit_0005.cpp'].decode())
    assert observed.count('.party_panel_xyz(')==out['unit_0005.cpp'].decode().count('.party_panel_xyz(')
    import instrument_name_text_units as names
    import instrument_texture_label_units as labels
    assert wide.composition_original('unit_0005.cpp',out['unit_0005.cpp'].decode())==files['unit_0005.cpp'].decode()
    assert wide.composition_original('unit_0006.cpp',out['unit_0006.cpp'].decode())==files['unit_0006.cpp'].decode()
    import instrument_recipe_pointer_units as recipe
    assert recipe.desktop_original('unit_0005.cpp',out['unit_0005.cpp'].decode())==files['unit_0005.cpp'].decode()
    profile=ui.active_profile()
    prefix='#include "at1_system_menu.hpp"\n'+ui.system_page_prefix(ui.system_page_binding(profile,profile.validate(raw)))
    for produced in (files,out):
        predecessor=produced['unit_0005.cpp'].decode()
        ui_source=prefix+ui.instrument_native_list(predecessor)
        assert ui.native_list_original(ui_source[len(prefix):])==predecessor
        with tempfile.TemporaryDirectory() as chain:
            (Path(chain)/'unit_0005.cpp').write_text(ui_source)
            (Path(chain)/'units.hpp').write_bytes((generated/'units.hpp').read_bytes())
            names.snapshot(Path(chain),elf)
        named='#include "at1_name_text.hpp"\n'+ui_source.replace('L_00116588:\n','L_00116588:\n    if (ps2::at1_name_text::observe(c, 0x00116588u)) return;\n',1).replace('L_00117640:\n','L_00117640:\n    if (ps2::at1_name_text::next_pass(c)) goto L_00117638;\n',1)
        labels.validate_complete_consumers({'unit_0005.cpp':named,'unit_0006.cpp':produced['unit_0006.cpp'].decode()},raw)
    print('PASS: complete wide/nonwide -> UI observer -> name snapshot -> texture label predecessor guards')
    # The older producer did not yet stamp HUD or portrait evidence. Start
    # from the pinned original and apply its complete two packet-store pairs.
    old_wrappers=files['unit_0005.cpp'].decode()
    for lo,hi,base in ((0x1147e8,0x114a28,13),(0x114ccc,0x114f44,12)):
        a,b=(old_wrappers.index(f'L_{pc:08X}:\n') for pc in (lo,hi))
        body=old_wrappers[a:b]
        for offset in (48,64):
            store=f'    st64((c.r[{base}].w[0] + {offset}u), c.r[14].d[0]);\n'
            assert body.count(store)==1
            body=body.replace(store,wide.observed_store(store,wide.SESSION+'.panel_xyz(c.r[17].w[0], c.r[14].d[0])'))
        old_wrappers=old_wrappers[:a]+body+old_wrappers[b:]
    ui.instrument_native_list(old_wrappers) # compatibility with prior producer
    bad=out['unit_0005.cpp'].decode().replace('.party_panel_xyz(c, c.r[17]', '.party_panel_xyz(c, c.r[18]',1)
    assert bad != out['unit_0005.cpp'].decode()
    try: ui.instrument_native_list(bad)
    except ValueError: pass
    else: raise AssertionError('altered producer authenticated')
    for name in files:
        altered=dict(files);altered[name]+=b' '
        try: wide.composition_transform(altered,True)
        except ValueError: pass
        else: raise AssertionError('unit drift accepted')
    print(f'PASS: exact retail templates, instruction words, {len(hooks)} source seams, UI composition, all unit drift refusals')
    include = Path(os.environ.get('AT1_RUNTIME_INCLUDE', ROOT/'upstream/runtime/runtime/include'))
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp)/'menu'
        source6=files['unit_0006.cpp'].decode()
        def prologue(pc,stop='    c.budget'):
            part=source6.split(f'L_{pc:08X}:\n',1)[1]
            return part.split(stop,1)[0]
        # Execute the actual four source prologues, not an authored stack layout.
        # Source call-return literals and branch selection are independently checked.
        for ret in (0x118248,0x11ba08,0x11a8f4,0x119a88):
            assert f'0x{ret:08X}u' in source6
        proof='void source_numeric_frames(ps2::Cpu &c) { using namespace ps2;\n'
        proof+='auto set32=[](Reg128 &r,std::uint32_t v){r.sd[0]=static_cast<std::int32_t>(v);};\n'
        for pc,ret in ((0x11b958,0x118248),(0x11a870,0x11ba08),(0x119a54,0x11a8f4),(0x119a94,0x119a88)):
            proof+=f'c.r[31].w[0]=0x{ret:x};\n'
            proof+=prologue(pc,'    c.r[18].d[0]' if pc==0x119a94 else '    c.budget')
        proof+='}\n'
        (Path(tmp)/'numeric_source_frames.hpp').write_text(proof)
        subprocess.run([os.environ.get('CXX','g++'), '-std=c++20','-O1','-g',
                        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
                        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                        '-DAT1_SOURCE_PROLOGUE','-I'+tmp,'-I'+str(ROOT/'native'),'-I'+str(include),
                        str(ROOT/'native/at1_widescreen.cpp'),
                        str(ROOT/'tests/generic_widescreen_cpu.cpp'),'-o',str(exe)],check=True)
        subprocess.run([str(exe),str(elf)],check=True,
                       env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))



def test_generic_widescreen(request, monkeypatch):
    import pytest
    elf = os.environ.get('AT1_RETAIL_ELF') or os.environ.get('AT1_ELF')
    if not elf:
        pytest.skip('requires AT1_RETAIL_ELF or AT1_ELF')
    monkeypatch.setenv('AT1_ELF', elf)
    monkeypatch.setenv('AT1_RETAIL_ELF', elf)
    if 'AT1_GENERATED_DIR' in os.environ:
        monkeypatch.setenv('AT1_WIDE_GENERATED', os.environ['AT1_GENERATED_DIR'])
    generated = request.getfixturevalue('wide_stage')
    monkeypatch.setenv('AT1_GENERATED_DIR', str(generated))
    main()


if __name__ == '__main__':
    main()

