"""Exact retail source ownership, replacing the retired Qmap DMA/GIF bridge."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[3]
RT=ROOT/'upstream/runtime/runtime'


def test_persistent_qmap_sources(tmp_path):
    raw=Path(os.environ.get('AT1_QMAP_AOT',os.environ.get('AT1_GENERATED','')))
    elf=Path(os.environ.get('AT1_QMAP_ELF',os.environ.get('AT1_ELF',str(ROOT/'game-data/boot.elf'))))
    if not (raw/'unit_0017.cpp').is_file() or not elf.is_file():
        pytest.skip('requires exact retail ELF and raw AOT')
    sys.path.insert(0,str(ROOT/'tools'))
    import resource_profile as profile
    import instrument_scene_units as scene
    import instrument_widescreen_units as wide
    image=profile.validate_elf(elf.read_bytes(),profile.load_profile())
    old=(raw/'unit_0017.cpp').read_text()
    transformed=scene.instrument_qmap_atlas(old,image)
    for kind in range(5):
        assert f'ps2::at1_qmap_atlas::render_world<{kind}>' in transformed
    for retired in ('prepare_source_corners','project_corners','emit_qmap_packet','written_quad','written_rect'):
        assert retired not in transformed
    with pytest.raises(ValueError,match='Qmap atlas AOT/ELF drift'):
        scene.instrument_qmap_atlas(old.replace('c.budget -= 68;\nL_0015CAB8:',
                                                'c.budget -= 69;\nL_0015CAB8:',1),image)
    files={name:(raw/name).read_bytes() for name in set(wide.QMAP_UNITS)|set(wide.SCENE_CLIP_UNITS)}
    qmap,_=wide.q38_transform(files)
    assert 'render_world<0>' in qmap['unit_0016.cpp'].decode()
    fields,_=wide.scene_clip_transform(files)
    assert wide.scene_clip_original(fields.decode())==files['unit_0015.cpp'].decode()
    scene.instrument_world_free((raw/'unit_00B6.cpp').read_text(),image)

    def rewrite(text):
        return re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'test_callee(c,0x\1,\2)',text)

    def wrap(name,text):
        return 'static void '+name+'(ps2::Cpu &c,unsigned depth=0){\n'+rewrite(text)+'}\n'

    oracle=wrap('retail_sprite_tail',scene.block(old,0x15c000,0x15c33c))
    sprite=(raw/'unit_0016.cpp').read_text()
    sprite=sprite[sprite.index('L_0015BCB0:\n'):sprite.rfind('}\n\n}')]
    sprite=sprite.replace('[[clang::musttail]] return unit_0017(c, 1u, depth);','return retail_sprite_tail(c,depth);')
    sprite=sprite.replace('[[clang::musttail]] return unit_0017(c, 14u, depth);',
                          'c.r[17].d[0]=ld64(c.r[29].w[0]+168);c.r[18].d[0]=ld64(c.r[29].w[0]+176);'
                          'c.r[31].d[0]=ld64(c.r[29].w[0]+184);set32(c.r[29],c.r[29].w[0]+192);c.pc=c.r[31].w[0];return;')
    oracle+=wrap('retail_0',sprite)
    for kind,lo,hi in ((1,0x15c33c,0x15cad0),(2,0x15cad0,0x15d184),
                       (3,0x15d848,0x15e034),(4,0x15d184,0x15d848)):
        oracle+=wrap(f'retail_{kind}',scene.block(old,lo,hi))
    oracle+='template<unsigned Kind> static void retail_qmap(ps2::Cpu &c){\n'
    for kind in range(5):oracle+=f'if constexpr(Kind=={kind})retail_{kind}(c);\n'
    oracle+='}\n'
    oracle+=wrap('retail_local_bounds',scene.block(old,0x15f5c4,0x15f63c))
    roster=scene.block(old,0x15f63c,0x15f730)
    roster=roster.replace('unit_0017(c, 126u, depth + 1u)','retail_local_bounds(c,depth+1)')
    roster=roster.replace('unit_0017(c, 132u, depth + 1u)','admitted_local_item(c)')
    oracle+=wrap('retail_local_roster',roster)
    setup=scene.block((raw/'unit_0016.cpp').read_text(),0x159e0c,0x159fb4)
    start=setup.index('    { const std::uint32_t t = c.r[15].w[0];')
    end=setup.index('\n',start)
    setup=setup[:start]+'''    if(c.r[15].w[0]!=0x159f38u)throw std::runtime_error("Qmap static mode target");
    c.pc=c.r[15].w[0]; goto L_00159F38;'''+setup[end:]
    oracle+=wrap('retail_static_mode',setup)
    oracle+=wrap('retail_static_descriptor_tail',
                 scene.block((raw/'unit_0018.cpp').read_text(),0x160ccc,0x160d38))
    setup=scene.block(old,0x15f840,0x15f8a0).replace(
        '[[clang::musttail]] return unit_0018(c, 47u, depth);',
        'throw std::runtime_error("Qmap static descriptor type");')
    start=setup.index('    { const std::uint32_t t = c.r[15].w[0];')
    setup=setup[:start]+'''    if(c.r[15].w[0]!=0x160cccu)throw std::runtime_error("Qmap static descriptor target");
    c.pc=c.r[15].w[0]; return retail_static_descriptor_tail(c,depth);
'''
    oracle+=wrap('retail_static_descriptor',setup)
    light=(raw/'unit_0027.cpp').read_text()
    probe=(raw/'unit_0030.cpp').read_text()
    oracle+=wrap('retail_light_probe',scene.block(probe,0x1c26e8,0x1c26f0))
    oracle+=wrap('retail_rectangle_light',scene.block(light,0x19de6c,0x19df70))
    quad=scene.block(light,0x19df70,0x19e0c8).replace(
        'unit_0030(c, 233u, depth + 1u)','retail_light_probe(c,depth+1)')
    oracle+=wrap('retail_quad_light',quad)
    (tmp_path/'retail_qmap_world_oracle.inc').write_text(oracle)
    exe=tmp_path/'qmap-world'
    command=shlex.split(os.environ.get('CXX','clang++'))+[
        '-std=c++20','-mavx2','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all',
        '-I'+str(RT/'include'),'-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(ROOT/'native'),'-I'+str(tmp_path),
        str(Path(__file__).with_name('qmap_corner_source_cpu.cpp')),'-o',str(exe)]
    subprocess.run(command,check=True,timeout=120)
    subprocess.run([str(exe),str(elf)],check=True,timeout=45)


def test_qmap_field_registry_projection_matches_retail(tmp_path):
    raw=Path(os.environ.get('AT1_QMAP_AOT',os.environ.get('AT1_GENERATED','')))
    elf=Path(os.environ.get('AT1_QMAP_ELF',os.environ.get('AT1_ELF',str(ROOT/'game-data/boot.elf'))))
    if not (raw/'unit_002B.cpp').is_file() or not (raw/'unit_002C.cpp').is_file() or not elf.is_file():
        pytest.skip('requires exact retail ELF and raw AOT')
    sys.path.insert(0,str(ROOT/'tools'))
    import resource_profile as profile
    import instrument_scene_units as scene
    import instrument_field_rooms as field_rooms

    image=profile.validate_elf(elf.read_bytes(),profile.load_profile())
    projector=(raw/'unit_002B.cpp').read_text()
    caller=(raw/'unit_002C.cpp').read_text()
    scene.validate_qmap_field_projection(projector,image)
    owned=scene.instrument_qmap_field_basis(caller,image)

    lo,hi,entry,_,_=scene.QMAP_FIELD_PROJECTION
    first,last,_,_=scene.QMAP_FIELD_PROJECTION_CALL
    projection=scene.block(projector,lo,hi)
    with pytest.raises(ValueError,match='projector source drift'):
        scene.validate_qmap_field_projection(projector.replace(
            projection,projection.replace('c.budget -= 20;','c.budget -= 19;',1),1),image)

    def rom_bytes(name,start,end):
        values=','.join(str(i) for i in image.read(start,end-start))
        return f'constexpr std::array<std::uint8_t,{end-start}> {name}{{{values}}};\n'

    fixture=(rom_bytes('caller_code',first,last)+rom_bytes('projector_code',lo,hi)+
             'void unit_002B(Cpu &c,unsigned entry,unsigned) {\n'
             f'    check(entry=={entry},"unexpected field projection entry");\n'
             '    ++projections;\n'+projection+'}\n')
    for name,source in (('retail_call',caller),('native_call',owned)):
        body=scene.block(source,first,last)
        fixture+=f'void {name}(Cpu &c,unsigned depth) {{\n'+body+'}\n'
    fixture+='void native_begin(Cpu &c) {\n'+scene.block(owned,0x1b0088,0x1b0090)+'}\n'
    for owner in field_rooms.SPANS:
        field_rooms.verify((raw/owner).read_text(),owner,image)
    material_files={owner:(raw/owner).read_bytes() for owner,*_ in field_rooms.ROOM_MATERIAL_SPANS}
    field_rooms.verify_room_material(material_files,image)
    owner='unit_0018.cpp'
    rejected=(raw/owner).read_text()
    native_rejected=field_rooms.instrument(rejected,owner,image)
    for prefix,source in (('retail',rejected),('native',native_rejected)):
        for lane,lo,hi in (('depth',0x160e18,0x160e74),('field',0x160e74,0x160f0c)):
            body=scene.block(source,lo,hi)
            fixture+=f'void {prefix}_rejected_{lane}(Cpu &c,unsigned depth=0) {{\n'+body+'}\n'
    stage_material=(raw/'unit_0016.cpp').read_text()
    def replace_line(body, fragment, new):
        matching=[line for line in body.splitlines() if fragment in line]
        assert len(matching)==1
        return body.replace(matching[0],new)

    sampler=scene.block(stage_material,0x159e0c,0x159e50)
    sampler=replace_line(sampler,'goto dispatch_entry;',
                         '    check(c.r[15].w[0]==0x159f38u,"retail sampler table"); goto L_00159F38;')
    fixture+='void retail_sampler(Cpu &c,unsigned depth) {\n'+sampler
    fixture+=scene.block(stage_material,0x159f38,0x159fb4)+'}\n'
    material=(raw/'unit_0017.cpp').read_text()
    begin=scene.block(material,0x15f840,0x15f8a0)
    begin=replace_line(begin,'[[clang::musttail]] return unit_0018',
                       '    check(c.r[15].d[0]!=0,"retail descriptor range"); c.r[16].d[0]=c.r[5].d[0];')
    begin=replace_line(begin,'goto dispatch_entry;',
                       '    check(c.r[15].w[0]==0x160cccu,"retail material table"); goto L_00160CCC;')
    fixture+='void retail_blend_begin(Cpu &c,unsigned depth) {\n'+begin
    fixture+=scene.block(rejected,0x160ccc,0x160d38)+'}\n'
    body=scene.block(rejected,0x160d38,0x160e18)
    fixture+='void retail_hidden_suffix(Cpu &c,unsigned depth) {\n'+body+'}\n'
    finish=material_files['unit_0005.cpp'].decode()
    fixture+='void retail_blend_callback(Cpu &c,unsigned entry,unsigned depth) {\n'
    fixture+='    if(entry==144)goto L_001164E4;\n    check(entry==142,"retail blend callback");\n'
    fixture+=scene.block(finish,0x1164b8,0x116510)+'}\n'
    screen=material_files['unit_0003.cpp'].decode()
    fixture+='void retail_screen_blend(Cpu &c,unsigned depth) {\n'
    fixture+=scene.block(screen,0x10ecdc,0x10ed04)+'}\n'
    (tmp_path/'retail_field_registry_projection.inc').write_text(fixture)

    exe=tmp_path/'field-registry-projector'
    command=shlex.split(os.environ.get('CXX','clang++'))+[
        '-std=c++20','-mavx2','-O1','-g','-ffp-contract=off',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all',
        '-I'+str(RT/'include'),'-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(ROOT/'native'),
        '-I'+str(tmp_path),str(Path(__file__).with_name('field_registry_projection_cpu.cpp')),'-o',str(exe)]
    subprocess.run(command,check=True,timeout=120)
    subprocess.run([str(exe)],check=True,timeout=30)
