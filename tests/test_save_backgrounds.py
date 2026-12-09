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
from native_compilation_fixture import compilation, compile_until
import instrument_dialogue_pointer_units as dialogue
import instrument_menu_keyboard_units as menu
import instrument_pointer_units as pointer
import instrument_recipe_pointer_units as recipe
import instrument_save_backgrounds_units as save


def test_exact_retail_predecessor_and_one_site(tmp_path, desktop_text_inputs):
    elf, _ = desktop_text_inputs
    prior = compilation('name_text')
    product = compilation('save_backgrounds')
    new = tmp_path / 'save'
    product.write(new)
    receipt = product.stages['save_backgrounds']
    changed = [name for name in product.files if prior.files[name] != product.files[name]]
    assert changed == [save.UNIT]
    assert prior.files[save.UNIT] == product.files[save.UNIT].removeprefix(save.INCLUDE).replace(
        b'    ps2::at1_save_phase_art::before_pack(c);\n', b'', 1)
    for name, digest in receipt['module_sources'].items():
        assert digest == save.sha((ROOT / name).read_bytes())
    assert receipt['elf']['owners'] == [f'res/IPU/SAVE_BG{i}.ipu' for i in (1, 2, 3)]
    with pytest.raises(ValueError, match='already|wrong AOT'):
        save.bind_unit(product.files[save.UNIT])
    other = tmp_path / 'wrong.elf'
    image = bytearray(elf.read_bytes()); image[10000] ^= 1; other.write_bytes(image)
    with pytest.raises(ValueError, match='ELF SHA-256'):
        save.authenticate_elf(other)
    compiler = shutil.which('clang++')
    assert compiler, 'real AOT compile requires clang++'
    runtime = ROOT / 'upstream/runtime/runtime/include'
    subprocess.run([compiler, '-std=c++20', '-I'+str(runtime), '-I'+str(ROOT/'native'),
                    '-I'+str(new), '-c', str(new/save.UNIT), '-o', str(tmp_path/'save-owner.o')],
                   check=True, timeout=60)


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
