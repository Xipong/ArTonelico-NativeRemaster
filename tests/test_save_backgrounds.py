"""Authentic Save/Load producer wiring, no window or save I/O."""
import json
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import build_windows as build
import instrument_dialogue_pointer_units as dialogue
import instrument_menu_keyboard_units as menu
import instrument_pointer_units as pointer
import instrument_recipe_pointer_units as recipe
import instrument_save_backgrounds_units as save


def test_exact_retail_predecessor_and_one_site(tmp_path,desktop_text_inputs):
    elf,raw=desktop_text_inputs
    assert (raw/save.UNIT).is_file()
    # Use the exact production predecessor; no manufactured predecessor receipt.
    dialogue.instrument(raw,tmp_path/'dialogue',elf)
    pointer.instrument(tmp_path/'dialogue',tmp_path/'pointer',elf,desktop_modal=True)
    recipe.instrument(tmp_path/'pointer',tmp_path/'recipe',elf,desktop_modal=True)
    prior=tmp_path/'menu'
    menu.instrument(tmp_path/'recipe',prior,elf)
    new=tmp_path/'save'
    receipt=build.apply_api_transform(ROOT/'tools/instrument_save_backgrounds_units.py',prior,new,elf)
    assert json.loads((new/save.RECEIPT).read_text())==receipt
    assert set(receipt['input'])==set(receipt['output'])
    assert [n for n in receipt['input'] if receipt['input'][n]!=receipt['output'][n]]==[save.UNIT]
    assert (prior/save.UNIT).read_bytes()==(new/save.UNIT).read_bytes().removeprefix(save.INCLUDE).replace(
        b'    ps2::at1_save_phase_art::before_pack(c);\n',b'',1)
    assert {*new.iterdir()}=={new/name for name in (*receipt['output'],save.RECEIPT)}
    for name,digest in receipt['module_sources'].items():
        assert digest==save.sha((ROOT/name).read_bytes())
    assert receipt['elf']['owners']==[f'res/IPU/SAVE_BG{i}.ipu' for i in (1,2,3)]
    no=tmp_path/'refused'
    with pytest.raises(ValueError,match='already applied'):
        save.instrument(new,no,elf)
    assert not no.exists()
    with (prior/save.UNIT).open('ab') as f:
        f.write(b'\n// unrelated drift outside decoded owner\n')
    with pytest.raises(ValueError,match='complete menu-keyboard predecessor identity drift'):
        save.instrument(prior,no,elf)
    assert not no.exists()
    drift=(raw/save.UNIT).read_bytes().replace(b'L_00134248:\n',b'L_00134248:\n    // body drift\n',1)
    with pytest.raises(ValueError,match='complete AOT decode owner drift'):
        save.bind_unit(drift)
    other=tmp_path/'wrong.elf'
    image=bytearray(elf.read_bytes());image[10000]^=1;other.write_bytes(image)
    with pytest.raises(ValueError,match='ELF SHA-256'):
        save.instrument(raw,no,other)
    assert not no.exists()
    compiler=shutil.which('clang++')
    assert compiler, 'real AOT compile requires clang++'
    r=ROOT/'upstream/runtime/runtime/include'
    subprocess.run([compiler,'-std=c++20','-I'+str(r),'-I'+str(ROOT/'native'),'-I'+str(new),'-c',str(new/save.UNIT),
                    '-o',str(tmp_path/'save-owner.o')],check=True,timeout=60)


def test_pack_hook_observes_only_its_source_ram(tmp_path):
    import os
    import shlex

    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    binary = tmp_path / 'save-background-ram'
    runtime = ROOT / 'upstream/runtime/runtime/include'
    subprocess.run([*compiler, '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I'+str(runtime), '-I'+str(ROOT/'native'),
                    str(ROOT/'tests/save_background_ram_cpu.cpp'), '-o', str(binary)],
                   check=True, timeout=60)
    subprocess.run([binary, tmp_path/'locale.at1savb'], check=True, timeout=15,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
