"""Exercise the exact pre-GIF instrumentation against the pinned retail AOT."""
from copy import deepcopy
from hashlib import sha256
import os
from pathlib import Path
import shutil
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
from build_windows import authored_transition_units
from instrument_authored_effect_units import MODE5_READ_ONLY, QUALIFICATION, RESULT, SCOPES, SITES, WAVE_UNITS, apply, plan


def test_authored_effect_binds_and_composes_without_owning_other_writers(tmp_path):
    elf,generated=(os.getenv(name) for name in ('AT1_ELF','AT1_SYSTEM_MENU_GENERATED'))
    if not elf or not generated:
        pytest.skip('requires pinned retail ELF and a verified AOT predecessor')
    elf,generated=Path(elf),Path(generated)
    source=tmp_path/'predecessor'
    source.mkdir()
    for name in sorted(set(SITES)|set(SCOPES)|{MODE5_READ_ONLY}):
        shutil.copyfile(generated/name,source/name)
    unrelated=source/'unit_00A0.cpp'
    unrelated.write_text('// unrelated producer must stay intact\n',encoding='ascii')
    # Compose an earlier transform outside the owned code region.
    dispatch=source/'unit_001F.cpp'
    dispatch.write_bytes(b'// independent predecessor observer\n'+dispatch.read_bytes())
    binding,files=plan(source,elf,profile=QUALIFICATION)
    assert set(binding['units'])==set(SITES)|set(SCOPES)
    assert all(before!=after for before,after in files.values())
    assert 'unit_001E.cpp' not in files
    before = {name: sha256((source/name).read_bytes()).hexdigest() for name in {*files, MODE5_READ_ONLY}}
    assert authored_transition_units(before, binding['units'])['unit_001E.cpp'] == before['unit_001E.cpp']
    output=tmp_path/'authored'
    apply(source,elf,output,binding,profile=QUALIFICATION)
    actual={name:(output/name).read_bytes() for name in files}
    assert (output/RESULT).is_file()
    assert actual['unit_001F.cpp'].count(b'::stage_wave(c)')==1
    assert actual['unit_001F.cpp'].count(b'::stage_mode5(c)')==1
    assert b'// independent predecessor observer' in actual['unit_001F.cpp']
    assert actual['unit_0016.cpp'].count(b'::projected_wave_tag(')==1
    assert actual['unit_0016.cpp'].count(b'::reuse_projected_vertex(')==1
    assert actual['unit_0018.cpp'].count(b'::record_rotated(c)')==1
    assert actual['unit_0009.cpp'].count(b'::hse_regs(')==2
    assert actual['unit_008F.cpp'].count(b'::clear_address(')==2
    assert b'::suppress_projected_wave(' not in actual['unit_0016.cpp']
    assert (output/unrelated.name).read_bytes()==unrelated.read_bytes()
    for name,(before,after) in files.items():
        assert actual[name]==after and (source/name).read_bytes()==before

    # Changed identity, changed call body, and running again on a previously
    # generated tree must all stop before publishing a fresh output.
    refused=tmp_path/'refused'
    wrong=deepcopy(binding)
    wrong['units']['unit_0009.cpp']['before']='0'*64
    with pytest.raises(ValueError,match='input binding drift'):
        apply(source,elf,refused,wrong,profile=QUALIFICATION)
    original=dispatch.read_bytes()
    dispatch.write_bytes(original.replace(b'L_0017F244:\n',b'L_0017F244:\n    /* drift */\n',1))
    with pytest.raises(ValueError,match='AOT body drift'):
        apply(source,elf,refused,binding)
    assert not refused.exists()
    with pytest.raises(ValueError,match='AOT body drift'):
        plan(output,elf)

    # Match the HSE lifetime hooks enabled in the real Windows translator.
    dispatch.write_bytes(original)
    hse=source/'unit_0009.cpp'
    body=hse.read_bytes()
    for label,hook in ((b'00126790',b'append_begin'),(b'00126ABC',b'reject_rotated'),
                       (b'00126EA0',b'append_complete')):
        marker=b'\nL_'+label+b':\n'
        assert body.count(marker)==1
        body=body.replace(marker,marker+b'    ps2::at1_hse_dma_hooks::'+hook+b'(c);\n',1)
    hse.write_bytes(body)
    composed, files=plan(source,elf,profile=QUALIFICATION)
    assert composed!=binding and files[hse.name][1].count(b'ps2::at1_hse_dma_hooks::')==3
    hse.write_bytes(body.replace(b'::reject_rotated(c)',b'::append_begin(c)',1))
    with pytest.raises(ValueError,match='AOT body drift'):
        plan(source,elf)

    hse.write_bytes(body)
    default, production=plan(source,elf)
    assert set(default['units']) == set(SITES) | WAVE_UNITS
    with pytest.raises(ValueError,match='input binding drift'):
        apply(source,elf,refused,composed)
    published=tmp_path/'production'
    apply(source,elf,published,default)
    for name in ('unit_0001.cpp','unit_0018.cpp'):
        assert (published/name).read_bytes() == (source/name).read_bytes()
    for name in production:
        assert b'::at1_hse_pose_cut::' not in production[name][1]
    final_dispatch=(published/'unit_001F.cpp').read_bytes()
    assert final_dispatch.count(b'::stage_mode5(c)')==1
    assert final_dispatch.count(b'::stage_wave(c)')==1
    assert final_dispatch.count(b'L_0017F1A8:\n    ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::mode5);\n')==1
    assert final_dispatch.count(b'L_0017F24C:\n    ps2::at1_effect_graph_cut::finish(c);\n')==1
    assert (published/'unit_001E.cpp').read_bytes() == (source/'unit_001E.cpp').read_bytes()
    for name in WAVE_UNITS - {hse.name}:
        assert production[name] == files[name]
    assert production[hse.name][1].count(b'::hse_regs(') == 2

    # A vertical author's implementation is an authenticated input even
    # though the transform leaves that unit byte-for-byte unchanged.
    vertical=source/'unit_001E.cpp'
    original=vertical.read_bytes()
    anchor=b'L_0017BB2C:\n'
    assert original.count(anchor)==1
    vertical.write_bytes(original.replace(anchor,anchor+b'    /* changed author */\n',1))
    with pytest.raises(ValueError,match='mode-5 AOT body drift'):
        plan(source,elf,profile=QUALIFICATION)
    with pytest.raises(ValueError,match='mode-5 AOT body drift'):
        plan(source,elf)
    with pytest.raises(ValueError,match='mode-5 AOT body drift'):
        apply(source,elf,refused,default)
    assert not refused.exists()
