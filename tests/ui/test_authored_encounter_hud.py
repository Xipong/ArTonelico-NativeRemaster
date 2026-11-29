"""Installed encounter atlas + pinned type-0 producer -> native window draw packet."""
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess

import pytest

from test_encounter_gauge_widescreen import ROOT, PINS, SPANS, wide
from artonelico_resources import read_elf_index, read_fp_index, decompress_lzr
from compare_battle_typography import decode_linear_indexed
from rendering.effects.test_battle_hse_gif import source as transport_source, FLAGS as TRANSPORT_FLAGS



def test_retail_authored_type0_hud(tmp_path):
    private = Path(os.environ.get('AT1_PRIVATE_ROOT') or ROOT.parents[1]/'builds/ArTonelicoNative/private')
    elf = Path(os.environ.get('AT1_ELF') or private/'game-data/retail-2f0a3fe2-components/boot.elf')
    aot = Path(os.environ.get('AT1_WIDE_GENERATED') or private/'generated/retail-2f0a3fe2-text-ascii')
    layout = elf.with_name('disc.at1layout')
    rpk = elf.parent/'assets/RPK.BIN'
    if not all(f.is_file() for f in (elf, layout, rpk, *(aot/n for n in wide.COMPOSITION_UNITS))):
        pytest.skip('retail installed components and exact private text-stage AOT are needed')
    wide.elf_binding(elf)
    retail = elf.read_bytes()
    # Independent source lookup through original indexes, not our C++ loader
    # offset, a texture handle, or matching the dimensions of another atlas.
    roots = read_elf_index(retail, rpk.stat().st_size)
    root, = [r for r in roots if r.name=='fpack/map.fp']
    member = read_fp_index(retail, 0x3febd0-0xff000, 8, root.size)[3]
    assert member.name=='res/TIM/map/AT_ENCOUNT.tm2.lzr'
    assert struct.unpack_from('<III',retail,0x40f284-0xff000)==(24,0x636301,0x94b7c8)
    assert retail[0x94b7c8-0xff000:].startswith(member.name.removesuffix('.lzr').encode()+b'\0')
    with rpk.open('rb') as source:
        source.seek(root.offset+member.offset)
        mat = decompress_lzr(source.read(member.size),maximum_size=33856)
    rgba,w,h = decode_linear_indexed(mat)
    assert (w,h)==(256,128)
    (tmp_path/'retail-atlas.rgba128').write_bytes(rgba)
    (tmp_path/'retail-atlas.tm2').write_bytes(mat)

    originals = {n:(aot/n).read_bytes() for n in wide.COMPOSITION_UNITS}
    transformed, _ = wide.composition_transform(originals, True)
    units = {unit: transformed[f'unit_{unit}.cpp'].decode() for unit in ('0005','0006','0032')}
    for unit,digest in PINS.items():
        contents=(aot/f'unit_{unit}.cpp').read_bytes()
        assert wide.sha(contents)==digest
        units[unit]=contents.decode()
    # Reuse the original runnable fixture's CPU/memory setup. Don't copy or
    # persist the pinned retail slices, and don't call GS in the native lane.
    old = (ROOT/'tests/ui/encounter_gauge_widescreen.cpp').read_text()
    fixture = old[:old.index('\nint main(')]
    fixture='bool live_integration=false, rewrite_before_finish=false;\n'+fixture
    # The full field wrapper is large/VU-heavy; run the exact call from it in
    # the gauge fixture (where kReturn is also checked when the callee returns).
    fixture=fixture.replace('constexpr unsigned kReturn=0x11111110;',
                            'const unsigned foreign_return=0x11111110;')
    prologue='    // Restore the mutable retail fill and descriptor, not synthetic packets.'
    assert fixture.count(prologue)==1
    fixture=fixture.replace(prologue,'    const unsigned kReturn=live_integration?0x199a7c:foreign_return;\n'+prologue)
    fixture=fixture.replace('    st32(kContext,packet_address);',
                            '    st32(kContext,packet_address);st32(kContext+4,packet_address);st32(kContext+80,1);')
    # 1147E8 keeps the real 10D954/10D908 texture-usage aging pass. Execute it
    # rather than the predecessor fixture's return-only state-call stub.
    texture_owner=(aot/'unit_0003.cpp').read_text()
    texture=texture_owner[texture_owner.index('L_0010D908:\n'):texture_owner.index('L_0010D980:\n')]
    assert wide.sha(texture.encode())=='58e2d605f08407940fd839b182f3bc7863dd4ffcc5e4dc47296976190d9a863d'
    old_texture='    c.pc=c.r[31].w[0];\n}'
    assert fixture.count(old_texture)==1
    fixture=fixture.replace(old_texture,'    if(live_integration) return fixture_aged_texture(c);\n'+old_texture)
    fixture=fixture.replace('void unit_0003(Cpu &c,unsigned entry,unsigned) {',
                            'void fixture_aged_texture(Cpu &c);\nvoid unit_0003(Cpu &c,unsigned entry,unsigned) {')
    fixture=fixture.replace('    st64(kTexture+32,kTex0);',
                            '    st64(kTexture+32,kTex0);\n'
                            '    if(live_integration){st16(kTexture,128);st16(kTexture+26,64);'
                            ' st32(kWidget-17172,7);st32(0xc26120+8,0);}\n')
    fixture += '\n'+(ROOT/'tests/ui/authored_encounter_hud.inc').read_text()
    include=ROOT/'upstream/runtime/runtime/include'
    header=(include/'ps2/generated.hpp').read_text()
    helpers=[next(line for line in header.splitlines() if line.startswith(prefix))
             for prefix in ('inline constexpr std::uint32_t kMaxDepth', 'inline void set32(')]
    helpers += re.findall(r'inline void fpu_compare\([^\n]+\n[^}]+}',header)
    fixture+='\nnamespace ps2 {\n'+'\n'.join(helpers)+'\n}\n'
    texture_call='if (depth < kMaxDepth) unit_0003(c, 173u, depth + 1u); else { c.pc = 0x0010D908u; return; }'
    assert texture.count(texture_call)==1
    texture=texture.replace(texture_call,'fixture_aging_impl(c);')
    aged,wrapper=texture.split('L_0010D954:\n',1)
    fixture+=('\nvoid fixture_aging_impl(Cpu &c) { '+aged+'}\n'
              'void fixture_aged_texture(Cpu &c) { '+wrapper+'}\n')
    for unit,name,src in [(u,'unit_'+u,text) for u,text in units.items()]+[
            ('0032','retail_unit_0032',originals[wide.GAUGE_UNIT].decode())]:
        body=''.join(src[src.index(f'L_{lo:08X}:\n'):src.index(f'L_{hi:08X}:\n')]
                     +'\nthrow std::runtime_error("slice fallthrough");\n' for lo,hi in SPANS[unit])
        labels=set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
        entries=[(entry,label) for entry,label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',src)
                 if label in labels]
        if unit in ('0005','000D'):
            line,=[line for line in body.splitlines() if f'entries_{unit}' in line]
            cases=('case 0x118b58:return unit_0006(c,43u,depth);' if unit=='0005' else ''.join(
                f'case 0x{address:X}:goto L_{address:08X};'
                for address in (0x1354c0,0x1354d4,0x1354f0,0x135504,0x135520,0x135534)))
            body=body.replace(line,'c.pc=c.r[15].w[0];switch(c.pc){'+cases+
                              'default:throw std::runtime_error("unselected table edge");}')
        if name=='retail_unit_0032':
            body=body.replace('unit_0032(c,','retail_unit_0032(c,')
        if name=='unit_0032':
            # Exact transformed before-call seam, not a re-created widget.
            assert body.count(wide.GAUGE_PREPARED_SOURCE)==1
            body=body.replace(wide.GAUGE_PREPARED_SOURCE,
                              wide.GAUGE_PREPARED_SOURCE+'    if (!live_integration) hud_before_call(c);\n')
            assert body.count(wide.GAUGE_FINISH_SOURCE)==1
            body=body.replace(wide.GAUGE_FINISH_SOURCE,
                              '    if(rewrite_before_finish) st64(kScratchpadBase+104,ld64(kScratchpadBase+104));\n'
                              +wide.GAUGE_FINISH_SOURCE)
        traps=sorted(set(re.findall(r'goto (L_[0-9A-F]+);',body))-labels)
        fixture+=(f'\nvoid {name}(Cpu &c,unsigned entry,unsigned depth) {{\n switch(entry){{'
                  +''.join(f'case {entry}u:goto {label};' for entry,label in entries)
                  +'default:throw std::runtime_error("unselected entry");}\n'+body
                  +''.join(f'{label}:throw std::runtime_error("unselected edge {label}");\n' for label in traps)+'}\n')
    cpp=tmp_path/'authored-hud.cpp'
    cpp.write_text(fixture)
    exe=tmp_path/'authored-hud'
    cxx=shlex.split(os.environ.get('CXX','g++'))
    subprocess.run([*cxx,'-std=c++20','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                    '-Wno-attributes','-I'+str(ROOT/'native'),'-I'+str(include),str(cpp),
                    str(ROOT/'native/at1_widescreen.cpp'), str(ROOT/'upstream/runtime/runtime/src/at1_encounter_gauge.cpp'),
                    str(ROOT/'native/at1_game_data_layout.cpp'),'-o',str(exe)],check=True,timeout=120)
    # The bytes reaching the real Path3/GIF/GS code below come from the
    # transformed/retail author executions, not a synthesized sprite packet.
    consumer=transport_source().rsplit('\nint main(',1)[0]
    assert consumer.count('void load_clut(std::uint64_t){}')==1
    consumer=consumer.replace('void load_clut(std::uint64_t){}',
                              'std::vector<std::uint64_t> clut_calls;'
                              'void load_clut(std::uint64_t value){clut_calls.push_back(value);}')

    cpp=tmp_path/'retail-consumer.cpp'
    cpp.write_text(consumer+'\n'+(ROOT/'tests/ui/authored_encounter_hud_consumer.inc').read_text())
    reader=tmp_path/'retail-consumer'
    subprocess.run([*cxx,*TRANSPORT_FLAGS,'-Wno-unused-function',str(cpp),'-o',str(reader)],check=True,timeout=120)
    # Exercise the exact producer/transport with and without logging. Marks
    # and render-owner retirement remain present in the ordinary path.
    qa_env = dict(os.environ, AT1_QA_ENCOUNTER_KICKS='1:120')
    for aspect in ('4:3','16:9'):
        emitted=tmp_path/'retail-paired-streams.bin'
        author=subprocess.run([exe,elf,layout,tmp_path/'retail-atlas.rgba128',tmp_path/'retail-atlas.tm2',emitted,aspect],
                              env=qa_env,
                              capture_output=True,text=True,check=True,timeout=30)
        print(author.stdout,end='')
        assert re.findall(r'submitted=1 expected_kicks=(\d+) marked=(\d+)',author.stderr)==[('2','2'),('3','3')]
        if aspect=='4:3':
            assert author.stderr.count('stage=bind refusal=hud_transport_disabled')==2
            assert author.stderr.count('stage=bind refusal=movie')==2
        gpu=subprocess.run([reader,emitted],env=qa_env,capture_output=True,text=True,check=True,timeout=30)
        print(gpu.stdout,end='')
        assert re.findall(r'part=(\d+) retired_kicks=1',gpu.stderr)==['1','2']*3+['1','2','3']*3

        quiet_env = dict(os.environ)
        quiet_env.pop('AT1_QA_ENCOUNTER_KICKS', None)
        quiet_emitted=tmp_path/'retail-paired-streams-quiet.bin'
        quiet_author=subprocess.run([exe,elf,layout,tmp_path/'retail-atlas.rgba128',tmp_path/'retail-atlas.tm2',
                                     quiet_emitted,aspect],env=quiet_env,
                                    capture_output=True,text=True,check=True,timeout=30)
        assert '[native-hud-encounter]' not in quiet_author.stderr
        assert quiet_emitted.read_bytes()==emitted.read_bytes()
        quiet_gpu=subprocess.run([reader,quiet_emitted],env=quiet_env,
                                  capture_output=True,text=True,check=True,timeout=30)
        assert '[native-hud-encounter]' not in quiet_gpu.stderr
