"""Compile text prefixes through the production CLI and reject changed raw input."""
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
RETAIL_ELF = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))


def command(name, *args):
    return subprocess.run([sys.executable, '-B', ROOT / 'tools' / name, *args],
                          capture_output=True, text=True)


def test_bound_text_prefixes_compile_and_refuse_changed_raw(tmp_path):
    if not RETAIL_ELF.is_file():
        pytest.skip('requires the retail ELF')
    if generated := os.environ.get('AT1_GENERATED'):
        raw = Path(generated)
        translator, entries = os.environ['AT1_TRANSLATOR'], os.environ['AT1_ENTRIES']
    else:
        from run_portable import generate_aot
        compiler = shutil.which(os.environ.get('CXX', 'c++'))
        if not compiler:
            pytest.skip('requires a C++ translator or AT1_GENERATED')
        receipt = generate_aot(tmp_path / 'aot', compiler, RETAIL_ELF)
        assert receipt['status'] == 'passed', receipt
        raw = tmp_path / 'aot/generated-raw'
        translator, entries = raw.parent / 'eerecomp', raw / 'bootstrap-entries.txt'
    inputs = ['--elf', RETAIL_ELF, '--translator', translator, '--entries', entries]
    for stage in ('text', 'ui_text'):
        output = tmp_path / stage
        args = ['--input', raw, *inputs, '--through', stage]
        result = command('native_compilation.py', *args, '--output', output)
        assert result.returncode == 0, result.stdout + result.stderr
        changed = next((unit for unit in raw.glob('*.cpp')
                        if unit.read_bytes() != (output / unit.name).read_bytes()), None)
        assert changed is not None
        assert (output / 'at1-native-compilation.json').is_file()
    stale = tmp_path / 'stale-raw'
    shutil.copytree(raw, stale)
    with (stale / changed.name).open('ab') as stream:
        stream.write(b'\n')
    refused = tmp_path / 'refused'
    result = command('native_compilation.py', '--input', stale, *inputs,
                     '--through', 'ui_text', '--output', refused)
    assert result.returncode != 0 and 'raw translation producer/inventory' in result.stderr
    assert not refused.exists()
