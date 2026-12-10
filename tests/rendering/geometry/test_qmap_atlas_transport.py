"""Exact retail source ownership, replacing the retired Qmap DMA/GIF bridge."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

from native_compilation_fixture import compilation
from aot_stage import source_block as block
from aot_slices import pc_dispatch

ROOT=Path(__file__).resolve().parents[3]
RT=ROOT/'upstream/runtime/runtime'


def decoded_item(source):
    # Expose the decoded dynamic jump destination to controlled callbacks.
    body = block(source, 0x15f730, 0x15f840)
    body, count = re.subn(r'c\.pc = t; if \(t - .*?return dispatch\(c, 0u, depth\);',
                          'c.pc = t; return true;', body)
    assert count == 1
    dispatch = pc_dispatch(body, 'throw std::runtime_error("unexpected Qmap item PC");')
    return ('template<auto unit_0016, auto unit_0017, auto unit_0005>\n'
            'bool decoded_item(Cpu &c,unsigned pc,unsigned depth) {\n' +
            dispatch + body.replace('return;', 'return false;') + '}\n')


def test_persistent_qmap_sources(tmp_path):
    raw=Path(os.environ.get('AT1_QMAP_AOT',os.environ.get('AT1_GENERATED','')))
    elf=Path(os.environ.get('AT1_QMAP_ELF',os.environ.get('AT1_ELF',str(ROOT/'game-data/boot.elf'))))
    if not (raw/'unit_0017.cpp').is_file() or not elf.is_file():
        pytest.skip('requires exact retail ELF and raw AOT')
    sys.path.insert(0,str(ROOT/'tools'))
    product = compilation('resource', raw=raw, elf=elf)
    old = product.original['unit_0017.cpp'].decode()
    qmap = product.files['unit_0017.cpp'].decode()
    for name in ('unit_0016.cpp', 'unit_0017.cpp'):
        (tmp_path / name).write_bytes(product.files[name])

    def rewrite(text):
        return re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'test_callee(c,0x\1,\2)',text)

    def wrap(name,text):
        return 'static void '+name+'(ps2::Cpu &c,unsigned depth=0){\n'+rewrite(text)+'}\n'

    oracle = decoded_item(qmap)
    oracle += ('template<auto unit_0017> void decoded_list(Cpu &c,unsigned depth) {\n' +
               block(qmap, 0x15f63c, 0x15f6dc) + '}\n')
    oracle+=wrap('retail_sprite_tail',block(old,0x15c000,0x15c33c))
    sprite=(raw/'unit_0016.cpp').read_text()
    sprite=sprite[sprite.index('L_0015BCB0:\n'):sprite.rfind('}\n\n}')]
    sprite=sprite.replace('[[clang::musttail]] return unit_0017(c, 1u, depth);','return retail_sprite_tail(c,depth);')
    sprite=sprite.replace('[[clang::musttail]] return unit_0017(c, 14u, depth);',
                          'c.r[17].d[0]=ld64(c.r[29].w[0]+168);c.r[18].d[0]=ld64(c.r[29].w[0]+176);'
                          'c.r[31].d[0]=ld64(c.r[29].w[0]+184);set32(c.r[29],c.r[29].w[0]+192);c.pc=c.r[31].w[0];return;')
    oracle+=wrap('retail_0',sprite)
    for kind,lo,hi in ((1,0x15c33c,0x15cad0),(2,0x15cad0,0x15d184),
                       (3,0x15d848,0x15e034),(4,0x15d184,0x15d848)):
        oracle+=wrap(f'retail_{kind}',block(old,lo,hi))
    oracle+='template<unsigned Kind> static void retail_qmap(ps2::Cpu &c){\n'
    for kind in range(5):oracle+=f'if constexpr(Kind=={kind})retail_{kind}(c);\n'
    oracle+='}\n'
    oracle+=wrap('retail_local_bounds',block(old,0x15f5c4,0x15f63c))
    roster=block(old,0x15f63c,0x15f730)
    roster=roster.replace('unit_0017(c, 126u, depth + 1u)','retail_local_bounds(c,depth+1)')
    roster=roster.replace('unit_0017(c, 132u, depth + 1u)','admitted_local_item(c)')
    oracle+=wrap('retail_local_roster',roster)
    setup=block((raw/'unit_0016.cpp').read_text(),0x159e0c,0x159fb4)
    start=setup.index('    { const std::uint32_t t = c.r[15].w[0];')
    end=setup.index('\n',start)
    setup=setup[:start]+'''    if(c.r[15].w[0]!=0x159f38u)throw std::runtime_error("Qmap static mode target");
    c.pc=c.r[15].w[0]; goto L_00159F38;'''+setup[end:]
    oracle+=wrap('retail_static_mode',setup)
    oracle+=wrap('retail_static_descriptor_tail',
                 block((raw/'unit_0018.cpp').read_text(),0x160ccc,0x160d38))
    setup=block(old,0x15f840,0x15f8a0).replace(
        '[[clang::musttail]] return unit_0018(c, 47u, depth);',
        'throw std::runtime_error("Qmap static descriptor type");')
    start=setup.index('    { const std::uint32_t t = c.r[15].w[0];')
    setup=setup[:start]+'''    if(c.r[15].w[0]!=0x160cccu)throw std::runtime_error("Qmap static descriptor target");
    c.pc=c.r[15].w[0]; return retail_static_descriptor_tail(c,depth);
'''
    oracle+=wrap('retail_static_descriptor',setup)
    light=(raw/'unit_0027.cpp').read_text()
    probe=(raw/'unit_0030.cpp').read_text()
    oracle+=wrap('retail_light_probe',block(probe,0x1c26e8,0x1c26f0))
    oracle+=wrap('retail_rectangle_light',block(light,0x19de6c,0x19df70))
    quad=block(light,0x19df70,0x19e0c8).replace(
        'unit_0030(c, 233u, depth + 1u)','retail_light_probe(c,depth+1)')
    oracle+=wrap('retail_quad_light',quad)
    (tmp_path/'retail_qmap_world_oracle.inc').write_text(oracle)
    exe=tmp_path/'qmap-world'
    compiler=[*shlex.split(os.environ.get('CXX','clang++')),'-std=c++20','-mavx2',
              '-I'+str(RT/'include'),'-I'+str(ROOT/'upstream/runtime/engine/include'),
              '-I'+str(ROOT/'native'),'-I'+str(raw),'-I'+str(tmp_path),
              '-fsanitize=address,undefined','-fno-sanitize-recover=all']
    # Execute the complete generated owners and their real PC-to-entry tables.
    # Unrelated guest routines need no implementation unless execution reaches them.
    library=tmp_path/'qmap-owners.so'
    subprocess.run([*compiler,'-O0','-fPIC','-shared',tmp_path/'unit_0016.cpp',
                    tmp_path/'unit_0017.cpp','-o',library],check=True,timeout=120)
    subprocess.run([*compiler,'-O1','-g',
                    Path(__file__).with_name('qmap_corner_source_cpu.cpp'),library,
                    '-Wl,--allow-shlib-undefined','-o',exe],check=True,timeout=120)
    subprocess.run([str(exe),str(elf)],check=True,timeout=45)


def test_qmap_field_registry_projection_matches_retail(tmp_path):
    raw=Path(os.environ.get('AT1_QMAP_AOT',os.environ.get('AT1_GENERATED','')))
    elf=Path(os.environ.get('AT1_QMAP_ELF',os.environ.get('AT1_ELF',str(ROOT/'game-data/boot.elf'))))
    if not (raw/'unit_002B.cpp').is_file() or not (raw/'unit_002C.cpp').is_file() or not elf.is_file():
        pytest.skip('requires exact retail ELF and raw AOT')
    sys.path.insert(0,str(ROOT/'tools'))
    import resource_profile as profile
    image=profile.validate_elf(elf.read_bytes(),profile.load_profile())
    product = compilation('resource', raw=raw, elf=elf)
    projector=product.original['unit_002B.cpp'].decode()
    caller=product.original['unit_002C.cpp'].decode()
    owned=product.files['unit_002C.cpp'].decode()
    lo,hi,entry=0x1afe60,0x1afeb0,246
    first,last=0x1b00f4,0x1b0104
    projection=block(projector,lo,hi)

    def rom_bytes(name,start,end):
        values=','.join(str(i) for i in image.read(start,end-start))
        return f'constexpr std::array<std::uint8_t,{end-start}> {name}{{{values}}};\n'

    fixture=(rom_bytes('caller_code',first,last)+rom_bytes('projector_code',lo,hi)+
             'void unit_002B(Cpu &c,unsigned entry,unsigned) {\n'
             f'    check(entry=={entry},"unexpected field projection entry");\n'
             '    ++projections;\n'+projection+'}\n')
    for name,source in (('retail_call',caller),('native_call',owned)):
        body=block(source,first,last)
        fixture+=f'void {name}(Cpu &c,unsigned depth) {{\n'+body+'}\n'
    fixture+='void native_begin(Cpu &c) {\n'+block(owned,0x1b0088,0x1b0090)+'}\n'
    fixture+=decoded_item(product.files['unit_0017.cpp'].decode())
    material_files = product.original
    owner='unit_0018.cpp'
    rejected=material_files[owner].decode()
    native_rejected=product.files[owner].decode()
    for prefix,source in (('retail',rejected),('native',native_rejected)):
        for lane,lo,hi in (('depth',0x160e18,0x160e74),('field',0x160e74,0x160f0c)):
            body=block(source,lo,hi)
            fixture+=f'void {prefix}_rejected_{lane}(Cpu &c,unsigned depth=0) {{\n'+body+'}\n'
    stage_material=(raw/'unit_0016.cpp').read_text()
    def replace_line(body, fragment, new):
        matching=[line for line in body.splitlines() if fragment in line]
        assert len(matching)==1
        return body.replace(matching[0],new)

    sampler=block(stage_material,0x159e0c,0x159e50)
    sampler=replace_line(sampler,'goto dispatch_entry;',
                         '    check(c.r[15].w[0]==0x159f38u,"retail sampler table"); goto L_00159F38;')
    fixture+='void retail_sampler(Cpu &c,unsigned depth) {\n'+sampler
    fixture+=block(stage_material,0x159f38,0x159fb4)+'}\n'
    material=(raw/'unit_0017.cpp').read_text()
    begin=block(material,0x15f840,0x15f8a0)
    begin=replace_line(begin,'[[clang::musttail]] return unit_0018',
                       '    check(c.r[15].d[0]!=0,"retail descriptor range"); c.r[16].d[0]=c.r[5].d[0];')
    begin=replace_line(begin,'goto dispatch_entry;',
                       '    check(c.r[15].w[0]==0x160cccu,"retail material table"); goto L_00160CCC;')
    fixture+='void retail_blend_begin(Cpu &c,unsigned depth) {\n'+begin
    fixture+=block(rejected,0x160ccc,0x160d38)+'}\n'
    body=block(rejected,0x160d38,0x160e18)
    fixture+='void retail_hidden_suffix(Cpu &c,unsigned depth) {\n'+body+'}\n'
    finish=material_files['unit_0005.cpp'].decode()
    fixture+='void retail_blend_callback(Cpu &c,unsigned entry,unsigned depth) {\n'
    fixture+='    if(entry==144)goto L_001164E4;\n    check(entry==142,"retail blend callback");\n'
    fixture+=block(finish,0x1164b8,0x116510)+'}\n'
    screen=material_files['unit_0003.cpp'].decode()
    fixture+='void retail_screen_blend(Cpu &c,unsigned depth) {\n'
    fixture+=block(screen,0x10ecdc,0x10ed04)+'}\n'
    (tmp_path/'retail_field_registry_projection.inc').write_text(fixture)

    exe=tmp_path/'field-registry-projector'
    command=shlex.split(os.environ.get('CXX','clang++'))+[
        '-std=c++20','-mavx2','-O1','-g','-ffp-contract=off',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all',
        '-I'+str(RT/'include'),'-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(ROOT/'native'),
        '-I'+str(tmp_path),str(Path(__file__).with_name('field_registry_projection_cpu.cpp')),'-o',str(exe)]
    subprocess.run(command,check=True,timeout=120)
    subprocess.run([str(exe)],check=True,timeout=30)
