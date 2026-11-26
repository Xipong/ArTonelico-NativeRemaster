"""Source-bound HiP composer binding for production and private qualification."""
import copy
from pathlib import Path
import os
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from build_windows import file_binding, qualify_authored_transition
import instrument_native_model_author_units as model
sys.path.pop(0)


@pytest.mark.parametrize("profile,private",[("at1-private-authored-effects-v1",True),("at1-native-pc-v1",False)])
def test_composed_model_author_binding(tmp_path, profile, private):
    gen = os.environ.get('AT1_GENERATED')
    installed = os.environ.get('AT1_MODEL_GAME_DATA')
    elf_path = os.environ.get('AT1_ELF') or (str(Path(installed)/'boot.elf') if installed else None)
    if not gen or not elf_path:
        pytest.skip('requires authenticated raw AOT and pinned ELF')
    source = tmp_path / 'incoming'; source.mkdir()
    for name in model.PINS:
        text = (Path(gen) / name).read_bytes()
        # Supported previous source observer at the same original label.
        if name == 'unit_0013.cpp':
            a = model.label(0x14f0d4).encode()
            text = text.replace(a, a+b'    ps2::at1_model_resource_hooks::loaded(c);\n',1)
        (source / name).write_bytes(text)
    elf = Path(elf_path)
    binding = tmp_path / 'native_model_author-hooks-binding.json'
    out = tmp_path / 'generated'
    runner = ROOT / 'tools/instrument_native_model_author_units.py'
    import subprocess
    command = [sys.executable,runner,'snapshot','--input',source,'--elf',elf,'--binding',binding]
    subprocess.run(command,check=True,timeout=15)
    subprocess.run(command[:2]+['apply']+command[3:]+['--output',out],check=True,timeout=15)
    selected = out / binding.name
    selected.write_bytes(binding.read_bytes())
    record = out/model.RESULT
    previous = {name:file_binding(source/name)['sha256'] for name in model.PINS}
    native = {'build_profile':profile,'elf_sha256':model.ELF_SHA,
              'qualify_native_models':private, 'native_model_author_hooks':{
                  'raw_inputs':{'generated_files':{name:file_binding(source/name) for name in model.PINS}},
                  'script':file_binding(runner),'binding':file_binding(selected),'receipt':file_binding(record)}}
    expected, qualified = qualify_authored_transition(out,native,previous,ROOT,mode='native_model_author')
    assert set(qualified['units'])==set(model.PINS)
    assert all(file_binding(out/name)['sha256']==expected[name] for name in qualified['units'])
    assert all(name in expected for name in (model.RESULT,*model.PINS))
    edited = (out/'unit_0013.cpp').read_text()
    assert edited.count('at1_model_resource_hooks::loaded(c);')==1
    assert edited.count('at1_native_model_ingress::loaded(c);')==1

    shape = (out/'unit_008D.cpp').read_text()
    assert shape.count('at1_native_model_ingress::shape_begin(c);')==1
    assert shape.count('at1_native_model_ingress::shape_end(c);')==1
    assert shape.count('at1_native_model_ingress::pre_vif(c);')==1

    wrong = copy.deepcopy(previous); wrong['unit_0013.cpp']='0'*64
    with pytest.raises(ValueError,match='predecessor'):
        qualify_authored_transition(out,native,wrong,ROOT,mode='native_model_author')
    wrong_profile = dict(native,build_profile='at1-unknown-v1')
    with pytest.raises(ValueError,match='invalid build profile'):
        qualify_authored_transition(out,wrong_profile,previous,ROOT,mode='native_model_author')
    unit = source/'unit_0013.cpp'
    unit.write_bytes(unit.read_bytes().replace(b'0x0014F0E0u',b'0x0014F0E4u',1))
    with pytest.raises(ValueError,match='predecessor drift'):
        model.plan(source,elf)
