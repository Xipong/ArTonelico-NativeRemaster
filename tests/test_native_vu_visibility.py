"""CPU receipt checks and optional execution of the pinned retail VU program.

The private stage requires AT1_ELF and AT1_VURECOMP. Original bytes and generated
code remain in pytest's temporary directory and are never printed or committed.
Set CXX to the production-compatible Clang compiler for the generated VU stage.
"""
import hashlib
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[1]
ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
PROGRAM_SHA256 = '8a59f2538101ad7b8b1c2f1990e73285a539bc1a82850bc22c6754424186463e'
PROGRAM_OFFSET = 0x2E2000
PROGRAM_SIZE = 1936


def compiler():
    command = shlex.split(os.environ.get('CXX', ''))
    if not command:
        found = shutil.which('clang++') or shutil.which('g++') or shutil.which('c++')
        if not found:
            pytest.skip('native VU visibility requires a local C++20 compiler')
        command = [found]
    return [*command, '-std=c++20', '-O1', '-g', '-mavx2',
            '-I', str(ROOT / 'native'), '-I', str(ROOT / 'upstream/runtime/runtime/include')]


def run(command, directory, label, timeout=180):
    log = directory / (label + '.log')
    with log.open('wb') as output:
        result = subprocess.run(command, cwd=ROOT, stdout=output, stderr=subprocess.STDOUT,
                                timeout=timeout)
    if result.returncode:
        pytest.fail(f'{label} failed with exit {result.returncode}; private log: {log}', pytrace=False)
    return log


@pytest.fixture(scope='module')
def cpu_binary(tmp_path_factory):
    directory = tmp_path_factory.mktemp('native-vu-cpu')
    binary = directory / 'native-vu-cpu'
    run([*compiler(), str(ROOT / 'tests/native_vu_visibility_cpu.cpp'), '-o', str(binary)],
        directory, 'compile-cpu')
    return binary, directory


def test_cpu_visibility(cpu_binary):
    binary, directory = cpu_binary
    log = run([str(binary)], directory, 'run-cpu')
    assert re.search(r'native VU visibility: \d+ checks passed', log.read_text())


def test_exact_retail_vu_visibility(tmp_path, cpu_binary):
    if not os.environ.get('AT1_ELF') or not os.environ.get('AT1_VURECOMP'):
        pytest.skip('exact retail VU execution requires local AT1_ELF and AT1_VURECOMP')
    elf, tool = Path(os.environ['AT1_ELF']).resolve(), Path(os.environ['AT1_VURECOMP']).resolve()
    if not elf.is_file() or not tool.is_file():
        pytest.skip('configured retail ELF or vurecomp is not available locally')
    source = elf.read_bytes()
    assert len(source) == 9974324, 'unexpected retail ELF size'
    assert hashlib.sha256(source).hexdigest() == ELF_SHA256, 'retail ELF SHA-256 mismatch'
    program = source[PROGRAM_OFFSET:PROGRAM_OFFSET + PROGRAM_SIZE]
    assert len(program) == PROGRAM_SIZE
    assert hashlib.sha256(program).hexdigest() == PROGRAM_SHA256, 'retail VU program SHA-256 mismatch'

    # Authenticate the real program and its changed/truncated negatives through
    # the same production helper exercised by the asset-free CPU harness.
    binary, directory = cpu_binary
    log = run([str(binary), str(elf)], directory, 'run-cpu-private')
    assert re.search(r'native VU visibility: \d+ checks passed', log.read_text())

    inputs, generated = tmp_path / 'private-input', tmp_path / 'private-generated'
    inputs.mkdir(); generated.mkdir()
    (inputs / '019F71EE8CD9AD13_0220.bin').write_bytes(program + bytes(16384 - len(program)))
    run([str(tool), str(inputs), str(generated)], tmp_path, 'generate-retail')
    units = [generated / name for name in ('vu1_000.cpp', 'vu1_table.cpp')]
    assert all(path.is_file() for path in units), 'vurecomp did not emit the expected VU unit and table'
    retail = tmp_path / 'native-vu-retail'
    run([*compiler(), str(ROOT / 'tests/native_vu_visibility_retail.cpp'),
         *map(str, units), '-o', str(retail)], tmp_path, 'compile-retail')
    log = run([str(retail)], tmp_path, 'run-retail')
    assert re.search(r'retail VU source and native visibility: \d+ checks passed', log.read_text())
