"""Authentic Save/Load producer wiring, no window or save I/O."""
import os
import shlex
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import build_windows as build
from native_compilation_fixture import compilation, compile_sources, assert_raw_mutations_rejected
from aot_stage import sha


def test_exact_retail_predecessor_and_one_site(tmp_path, raw_aot):
    elf = Path(os.environ['AT1_ELF'])
    prior = compilation('name_text', raw=raw_aot, elf=elf)
    product = compilation('save_backgrounds', raw=raw_aot, elf=elf)
    new = tmp_path / 'save'
    product.write(new)
    receipt = product.stages['save_backgrounds']
    changed = [name for name in product.files if prior.files[name] != product.files[name]]
    unit = 'unit_000D.cpp'
    assert changed == [unit]
    assert receipt['hooks'] == {'00134248': {'event': 'before', 'callee': 'ps2::at1_save_phase_art::before_pack',
                                           'result': 'continue', 'arguments': ['cpu']}}
    assert product.files[unit].count(b'ps2::at1_save_phase_art::before_pack(c);') == 1
    for name, digest in receipt['module_sources'].items():
        assert digest == sha((ROOT / name).read_bytes())
    assert receipt['elf']['owners'] == [f'res/IPU/SAVE_BG{i}.ipu' for i in (1, 2, 3)]
    assert_raw_mutations_rejected(tmp_path, [(unit, product.files[unit])], raw=product.origin, elf=elf)
    other = tmp_path / 'wrong.elf'
    image = bytearray(elf.read_bytes()); image[10000] ^= 1; other.write_bytes(image)
    with pytest.raises(ValueError, match='ELF'):
        compile_sources(product.origin, other, through='save_backgrounds')
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    assert compiler and shutil.which(compiler[0]), 'real AOT compile requires Clang C++20 (CXX)'
    runtime = ROOT / 'upstream/runtime/runtime/include'
    subprocess.run([*compiler, '-std=c++20', '-I'+str(runtime), '-I'+str(runtime.parents[1] / 'core/runtime/include'), '-I'+str(ROOT/'native'),
                    '-I'+str(new), '-c', str(new/unit), '-o', str(tmp_path/'save-owner.o')],
                   check=True, timeout=60)


def test_pack_hook_observes_only_its_source_ram(tmp_path):
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    binary = tmp_path / 'save-background-ram'
    runtime = ROOT / 'upstream/runtime/runtime/include'
    subprocess.run([*compiler, '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I'+str(runtime), '-I'+str(runtime.parents[1] / 'core/runtime/include'), '-I'+str(ROOT/'native'),
                    str(ROOT/'tests/save_background_ram_cpu.cpp'), '-o', str(binary)],
                   check=True, timeout=60)
    arguments=[binary, tmp_path/'locale.at1savb']
    if stock:=os.environ.get('AT1_SAVE_BG_RGB'):
        arguments.append(Path(stock))
    subprocess.run(arguments, check=True, timeout=15,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
