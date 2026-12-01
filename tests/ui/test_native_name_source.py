"""Actual retail name owner -> native painter; deterministic synthetic font."""
from pathlib import Path
import hashlib
import os
import shlex
import subprocess
import pytest
ROOT=Path(__file__).resolve().parents[2]


def test_native_name_source(tmp_path):
    elf=Path(os.environ.get('AT1_ELF',ROOT/'game-data/boot.elf'))
    if not elf.is_file():pytest.skip('requires authenticated retail AT1_ELF')
    assert hashlib.sha256(elf.read_bytes()).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    binary=tmp_path/'name-source'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
        '-ffunction-sections','-fdata-sections','-Wl,--gc-sections',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
        str(ROOT/'tests/ui/native_name_source_cpu.cpp'),'-o',str(binary)],check=True,timeout=120)
    subprocess.run([str(binary),str(elf)],check=True,timeout=60,
        env=os.environ|{'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
