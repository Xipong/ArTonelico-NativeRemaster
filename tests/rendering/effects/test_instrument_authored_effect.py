"""Exercise the exact pre-GIF instrumentation against the pinned retail AOT."""
from copy import deepcopy
from hashlib import sha256
import os
from pathlib import Path
import shutil
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
from build_windows import authored_transition_units
from instrument_authored_effect_units import EFFECT_UNITS, PRODUCTION, RESULT, SCOPES, SITES, SOURCE_HELPERS, apply, plan


def test_authored_effect_binds_and_composes_without_owning_other_writers(tmp_path):
    elf,generated=(os.getenv(name) for name in ('AT1_ELF','AT1_SYSTEM_MENU_GENERATED'))
    if not elf or not generated:
        pytest.skip('requires pinned retail ELF and a verified AOT predecessor')
    elf,generated=Path(elf),Path(generated)
    source=tmp_path/'predecessor'
    source.mkdir()
    for name in sorted(set(SITES)|set(SCOPES)|set(SOURCE_HELPERS)|{'unit_0001.cpp','unit_000B.cpp','unit_0016.cpp','unit_008F.cpp'}):
        shutil.copyfile(generated/name,source/name)
    unrelated=source/'unit_00A0.cpp'
    unrelated.write_text('// unrelated producer must stay intact\n',encoding='ascii')
    # Compose an earlier transform outside the owned code region.
    dispatch=source/'unit_001F.cpp'
    dispatch.write_bytes(b'// independent predecessor observer\n'+dispatch.read_bytes())
    binding,files=plan(source,elf,profile=PRODUCTION)
    assert set(binding['units'])==set(SITES)|set(SCOPES)
    assert all(before!=after for before,after in files.values())
    assert 'unit_001E.cpp' in files
    before = {name: sha256((source/name).read_bytes()).hexdigest() for name in files}
    assert authored_transition_units(before, binding['units'])['unit_001E.cpp'] == binding['units']['unit_001E.cpp']['after']
    output=tmp_path/'authored'
    apply(source,elf,output,binding,profile=PRODUCTION)
    actual={name:(output/name).read_bytes() for name in files}
    assert (output/RESULT).is_file()
    assert actual['unit_001F.cpp'].count(b'::stage_wave(c)')==1
    assert actual['unit_001F.cpp'].count(b'::stage_mode5(c)')==1
    assert actual['unit_001F.cpp'].count(b'::stage_plain(c)')==2
    assert actual['unit_001F.cpp'].count(b'::stage_layered(c)')==1
    assert b'// independent predecessor observer' in actual['unit_001F.cpp']
    assert (output/'unit_0016.cpp').read_bytes()==(source/'unit_0016.cpp').read_bytes()
    assert actual['unit_001E.cpp'].count(b'::surface(c,')==4
    assert b'::record_rotated(c)' not in actual['unit_0018.cpp']
    assert actual['unit_0018.cpp'].count(b'::retain_position(c)')==1
    assert actual['unit_0018.cpp'].count(b'::prepare(c)')==1
    assert actual['unit_0018.cpp'].count(b'::flush(c,depth)')==1
    for hook in (b'::spawn(c)', b'::advance(c)'):
        assert actual['unit_0018.cpp'].count(hook)==1
    assert actual['unit_0018.cpp'].count(b'::clear_pool(c)')==2
    assert actual['unit_000B.cpp'].count(b'::camera_model(c)')==1
    assert actual['unit_0009.cpp'].count(b'::hse_prepare(c)')==1
    assert actual['unit_0009.cpp'].count(b'::projected_hse_prepare(c)')==1
    rectangle = actual['unit_0009.cpp']
    assert rectangle.count(b'battle_body::Shape::rectangle') == 1
    assert b'\nL_00127EFC:\n    if (ps2::at1_scene_capture::battle_body::submit(c))' in rectangle
    assert b'::projected_hse_regs(' not in actual['unit_000A.cpp']
    battle = actual['unit_000A.cpp']
    assert battle.count(b'battle_body::prepare(') == 2
    for resume in (b'00128200', b'001285B4'):
        assert b'\nL_' + resume + b':\n    if (ps2::at1_scene_capture::battle_body::submit(c))' in battle
    assert (output/'unit_008F.cpp').read_bytes()==(source/'unit_008F.cpp').read_bytes()
    assert actual['unit_001E.cpp'].count(b'::clear_finish(c,depth)')==2
    assert (output/unrelated.name).read_bytes()==unrelated.read_bytes()
    for name,(before,after) in files.items():
        assert actual[name]==after and (source/name).read_bytes()==before

    # Changed identity, changed call body, and running again on a previously
    # generated tree must all stop before publishing a fresh output.
    refused=tmp_path/'refused'
    wrong=deepcopy(binding)
    wrong['units']['unit_0009.cpp']['before']='0'*64
    with pytest.raises(ValueError,match='input binding drift'):
        apply(source,elf,refused,wrong,profile=PRODUCTION)
    original=dispatch.read_bytes()
    dispatch.write_bytes(original.replace(b'L_0017F244:\n',b'L_0017F244:\n    /* drift */\n',1))
    with pytest.raises(ValueError,match='AOT body drift'):
        apply(source,elf,refused,binding)
    assert not refused.exists()
    with pytest.raises(ValueError,match='AOT body drift'):
        plan(output,elf)

    # Two exact source-owned admissions: mutation of the simulation store
    # or of the previously unchanged sorter is not a valid author graph.
    for name, old, new in (
            ('unit_0018.cpp',b'L_001633FC:\n',b'L_001633FC:\n    /* changed age */\n'),
            ('unit_000B.cpp',b'L_0012F228:\n',b'L_0012F228:\n    /* changed sorter */\n')):
        path=source/name
        clean=path.read_bytes()
        assert clean.count(old)==1
        path.write_bytes(clean.replace(old,new,1))
        with pytest.raises(ValueError,match='particle.*AOT body drift'):
            plan(source,elf,profile=PRODUCTION)
        path.write_bytes(clean)

    # Match the HSE lifetime hooks enabled in the real Windows translator.
    dispatch.write_bytes(original)
    hse=source/'unit_0009.cpp'
    body=hse.read_bytes()
    for label,hook in ((b'00126790',b'append_begin'),(b'00126ABC',b'reject_rotated'),
                       (b'00126EA0',b'append_complete')):
        marker=b'\nL_'+label+b':\n'
        assert body.count(marker)==1
        body=body.replace(marker,marker+b'    ps2::at1_hse_dma_hooks::'+hook+b'(c);\n',1)
    marker=b'\nL_00127F08:\n'
    body=body.replace(marker,marker+b'    ps2::at1_scene_capture::sprite_begin(c);\n',1)
    plain_condition=b'const bool t = c.r[2].d[0] != 0ull;'

    def visibility_condition(pc):
        return f'const bool t = !ps2::at1_widescreen::session().native_sprite_visible(c, 0x{pc:08X}u);'.encode()

    def add_visibility(text, pc):
        label=f'\nL_{pc:08X}:\n'.encode()
        assert text.count(label)==1
        prefix,_,tail=text.partition(label)
        site,next_label,rest=tail.partition(b'\nL_')
        assert site.count(plain_condition)==1
        return prefix+label+site.replace(plain_condition,visibility_condition(pc),1)+next_label+rest

    body=add_visibility(body,0x127e40)
    projected=source/'unit_000A.cpp'
    projected_body=projected.read_bytes()
    for label,hook in ((b'0012820C',b'ps2::at1_battle_pointer::notify(c, ps2::at1_battle_pointer::Seam::hse_reserve_a);'),
                       (b'001285C0',b'ps2::at1_battle_pointer::notify(c, ps2::at1_battle_pointer::Seam::hse_reserve_b);'),
                       (b'00128728',b'ps2::at1_scene_capture::sprite_end(c);\n    ps2::at1_battle_pointer::notify(c, ps2::at1_battle_pointer::Seam::body_drawn);')):
        marker=b'\nL_'+label+b':\n'
        assert projected_body.count(marker)==1
        projected_body=projected_body.replace(marker,marker+b'    '+hook+b'\n',1)
    for pc in (0x128144,0x1284f8):
        projected_body=add_visibility(projected_body,pc)
    projected.write_bytes(projected_body)
    hse.write_bytes(body)
    composed, files=plan(source,elf,profile=PRODUCTION)
    assert composed!=binding and files[hse.name][1].count(b'ps2::at1_hse_dma_hooks::')==3
    assert files[hse.name][1].count(b'::sprite_begin(c)')==1
    assert files[projected.name][1].count(b'::sprite_end(c)')==1
    assert files[projected.name][1].count(b'::at1_battle_pointer::notify(')==3
    for path,original,pc in ((hse,body,0x127e40),(projected,projected_body,0x128144),
                            (projected,projected_body,0x1284f8)):
        assert files[path.name][1].count(visibility_condition(pc))==1
        # Each predicate argument belongs to exactly one source branch.
        # Another known argument must not normalize to the same retail SHA.
        for other_pc in ({0x127e40,0x128144,0x1284f8}-{pc}):
            path.write_bytes(original.replace(visibility_condition(pc),visibility_condition(other_pc),1))
            with pytest.raises(ValueError,match='projected-HSE AOT body drift'):
                plan(source,elf)
        path.write_bytes(original)
    # Move the first predicate to the other eligible branch, leaving its
    # own branch uninstrumented. A global normalization accepted this edit.
    moved=projected_body.replace(visibility_condition(0x128144),plain_condition,1)
    moved=moved.replace(visibility_condition(0x1284f8),visibility_condition(0x128144),1)
    projected.write_bytes(moved)
    with pytest.raises(ValueError,match='projected-HSE AOT body drift'):
        plan(source,elf)
    projected.write_bytes(projected_body)
    projected.write_bytes(projected_body.replace(b'Seam::hse_reserve_b',b'Seam::hse_reserve_a',1))
    with pytest.raises(ValueError,match='projected-HSE AOT body drift'):
        plan(source,elf)
    projected.write_bytes(projected_body)
    hse.write_bytes(body.replace(b'::reject_rotated(c)',b'::append_begin(c)',1))
    with pytest.raises(ValueError,match='AOT body drift'):
        plan(source,elf)

    hse.write_bytes(body)
    default, production=plan(source,elf)
    assert set(default['units']) == set(SITES) | EFFECT_UNITS
    assert default == composed
    published=tmp_path/'production'
    apply(source,elf,published,default)
    for name in ('unit_0001.cpp',):
        assert (published/name).read_bytes() == (source/name).read_bytes()
    for name in production:
        assert b'::at1_hse_pose_cut::' not in production[name][1]
    final_dispatch=(published/'unit_001F.cpp').read_bytes()
    assert final_dispatch.count(b'::stage_mode5(c)')==1
    assert final_dispatch.count(b'::stage_wave(c)')==1
    assert final_dispatch.count(b'::stage_plain(c)')==2
    assert final_dispatch.count(b'::stage_layered(c)')==1
    for pc,author in (('0017F190','plain'),('0017F214','plain'),('0017F234','layered')):
        assert final_dispatch.count((f'L_{pc}:\n    ps2::at1_effect_graph_cut::finish(c, '
            f'ps2::at1_effect_graph_cut::Author::{author});\n').encode())==1
    assert final_dispatch.count(b'L_0017F1A8:\n    ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::mode5);\n')==1
    assert final_dispatch.count(b'L_0017F24C:\n    ps2::at1_effect_graph_cut::finish(c);\n')==1
    assert (published/'unit_001E.cpp').read_bytes() == production['unit_001E.cpp'][1]
    for name in EFFECT_UNITS - {hse.name}:
        assert production[name] == files[name]
    assert production[hse.name][1].count(b'::hse_prepare(c)') == 1

    for name,label in (('unit_0009.cpp',b'00127ABC'),('unit_000A.cpp',b'00128144'),
                       ('unit_000A.cpp',b'00128F2C')):
        helper=source/name
        original_helper=helper.read_bytes()
        anchor=b'L_'+label+b':\n'
        assert original_helper.count(anchor)==1
        helper.write_bytes(original_helper.replace(anchor,anchor+b'    /* changed projected helper */\n',1))
        with pytest.raises(ValueError,match='projected-HSE AOT body drift'):
            plan(source,elf)
        helper.write_bytes(original_helper)

    for name,spans in SOURCE_HELPERS.items():
        helper=source/name
        original_helper=helper.read_bytes()
        for lo,_,_ in spans:
            anchor=f'L_{lo:08X}:\n'.encode()
            helper.write_bytes(original_helper.replace(anchor,anchor+b'    /* changed arithmetic helper */\n',1))
            with pytest.raises(ValueError,match='helper AOT body drift'):
                plan(source,elf)
        helper.write_bytes(original_helper)

    # A source call can remain identical while its helper changes. Every
    # newly retired author's implementation must still authenticate before
    # any generated output is published.
    for name,label in (('unit_001E.cpp',b'001799B0'),('unit_001F.cpp',b'0017E110')):
        helper=source/name
        original_helper=helper.read_bytes()
        anchor=b'L_'+label+b':\n'
        assert original_helper.count(anchor)==1
        helper.write_bytes(original_helper.replace(anchor,anchor+b'    /* changed helper */\n',1))
        with pytest.raises(ValueError,match='plain-effect AOT body drift'):
            plan(source,elf)
        helper.write_bytes(original_helper)

    # Every removed wave writer remains an authenticated input.
    vertical=source/'unit_001E.cpp'
    original=vertical.read_bytes()
    anchor=b'L_0017BB2C:\n'
    assert original.count(anchor)==1
    vertical.write_bytes(original.replace(anchor,anchor+b'    /* changed author */\n',1))
    with pytest.raises(ValueError,match='mode-5 AOT body drift'):
        plan(source,elf,profile=PRODUCTION)
    with pytest.raises(ValueError,match='mode-5 AOT body drift'):
        plan(source,elf)
    with pytest.raises(ValueError,match='mode-5 AOT body drift'):
        apply(source,elf,refused,default)
    assert not refused.exists()
