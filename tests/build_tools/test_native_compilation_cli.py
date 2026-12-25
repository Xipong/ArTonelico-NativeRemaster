"""Exercise the existing native compiler CLI rather than another build wrapper."""
import os
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
PATHS = {'input': 'AT1_GENERATED', 'elf': 'AT1_ELF',
         'translator': 'AT1_TRANSLATOR', 'entries': 'AT1_ENTRIES'}


def compile_cli(output, env, *options):
    return subprocess.run([sys.executable, '-B', ROOT / 'tools/native_compilation.py',
                           '--through', 'fastboot', '--output', output, *options],
                          env=env, capture_output=True, text=True, timeout=180)


@pytest.mark.parametrize('kind', ['occupied', 'inside'])
def test_output_admission_precedes_compilation(tmp_path, kind):
    raw = tmp_path / 'raw'
    raw.mkdir()
    marker = raw / 'keep'
    marker.write_bytes(b'preserve')
    output = raw / 'nested' if kind == 'inside' else tmp_path / 'occupied'
    if kind == 'occupied':
        output.mkdir()
    env = {**os.environ, 'AT1_GENERATED': str(raw)}
    env.update({variable: str(tmp_path / 'not-needed') for name, variable in PATHS.items() if name != 'input'})
    result = compile_cli(output, env)
    assert result.returncode != 0
    assert ('input/output overlap' if kind == 'inside' else 'existing output refused') in result.stderr
    assert 'Traceback' not in result.stderr
    assert marker.read_bytes() == b'preserve'
    assert output.exists() == (kind == 'occupied')
    if kind == 'occupied':
        assert not list(output.iterdir())


def test_environment_defaults_and_explicit_paths_emit_same_retail_receipt(tmp_path):
    if not all(os.environ.get(variable) for variable in PATHS.values()):
        pytest.skip('requires authenticated raw AOT, ELF, translator and bootstrap entries')
    env = os.environ.copy()
    explicit = [value for name, variable in PATHS.items() for value in ('--' + name, env[variable])]
    wrong_env = {**env, **{variable: str(tmp_path / 'not-used') for variable in PATHS.values()}}
    first, second = tmp_path / 'env', tmp_path / 'explicit'
    for result in (compile_cli(first, env), compile_cli(second, wrong_env, *explicit)):
        assert result.returncode == 0, result.stdout + result.stderr
    assert {p.name: p.read_bytes() for p in first.iterdir()} == {p.name: p.read_bytes() for p in second.iterdir()}

    different_entries = tmp_path / 'different-entries.txt'
    different_entries.write_bytes(Path(env['AT1_ENTRIES']).read_bytes() + b'\n')
    refused = tmp_path / 'refused'
    result = compile_cli(refused, env, '--entries', different_entries)
    assert result.returncode != 0
    assert 'native generation producer differs from admitted raw translator/entries/ELF: entries' in result.stderr
    assert 'Traceback' not in result.stderr and not refused.exists()
