"""The real movie producer publishes tight, immutable CT32 frames until consumption."""
import os
from pathlib import Path
import pytest
from native_fixture_build import NativeProgram, ROOT, SANITIZERS, run_native

def test_compact_movie_publication(tmp_path):
    elf=Path(os.environ.get('AT1_ELF',str(ROOT/'game-data/boot.elf')))
    if not elf.is_file():
        pytest.skip('requires retail ELF for authenticated subtitle binding')
    binary=NativeProgram(
        sources=('tests/runtime/native_movie_compact_cpu.cpp',),
        includes=('upstream/runtime/runtime/include','native'),
        flags=('-O1','-UNDEBUG','-ffunction-sections','-fdata-sections',*SANITIZERS),
        link=('-Wl,--gc-sections',),compiler='clang++',
    ).build(tmp_path/'movie-compact')
    run_native(binary,elf,expect=('PASS compact movie publication',),timeout=45)
