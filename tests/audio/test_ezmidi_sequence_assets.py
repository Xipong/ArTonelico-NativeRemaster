"""Verify the EzMIDI decoder against the original mounted sequence roster."""

import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))

from artonelico_resources import decompress_lzr, read_elf_index, read_fp_index
from resource_profile import load_profile, validate_elf


def test_ezmidi_sequence_assets(tmp_path):
    if not (media := os.environ.get('AT1_INSTALLED_TEST_DATA')):
        pytest.skip('set AT1_INSTALLED_TEST_DATA to the installed retail layout')
    media = Path(media)
    elf = (media / 'boot.elf').read_bytes()
    validate_elf(elf, load_profile())
    pack = media / 'assets/RPK.BIN'
    roster = {row.name: row for row in read_elf_index(elf, pack.stat().st_size)}
    roots = (0x40b500, *(0x40bac4 + 12 * i for i in range(5)),
             *(0x40bb00 + 12 * i for i in range(33)))
    assert len(roots) == 39
    expected = {name for name in roster if re.fullmatch(r'fpack/(bgm_|se_|seenv_).*\.fp', name)}
    asset_dir = tmp_path / 'sequences'
    asset_dir.mkdir()
    seen = set()
    with pack.open('rb') as archive:
        for root in roots:
            name_va, table_va, count = struct.unpack_from('<3I', elf, root - 0xff000)
            name_offset = name_va - 0xff000
            name = elf[name_offset:elf.index(b'\0', name_offset)].decode('ascii')
            assert name in expected and name not in seen and count == 3
            seen.add(name)
            resource = roster[name]
            sequence, header, body = read_fp_index(elf, table_va - 0xff000, count, resource.size)
            assert sequence.name.endswith('.sq.lzr')
            assert header.name.endswith('.hd.lzr')
            assert body.name.endswith('.bd')
            archive.seek(resource.offset + sequence.offset)
            (asset_dir / Path(name).name).write_bytes(decompress_lzr(archive.read(sequence.size)))
    assert seen == expected

    fixture = tmp_path / 'decode'
    include = ROOT / 'upstream/runtime/runtime/src/iop'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1',
        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
        '-I', str(include), str(ROOT / 'tests/audio/ezmidi_sequence_assets_cpu.cpp'),
        '-o', str(fixture),
    ], check=True, timeout=120)
    subprocess.run([str(fixture), str(asset_dir)], check=True, timeout=30)


def test_ezmidi_retail_voice_pcm(tmp_path):
    if not (media := os.environ.get('AT1_INSTALLED_TEST_DATA')):
        pytest.skip('set AT1_INSTALLED_TEST_DATA to the installed retail layout')
    media = Path(media)
    elf = (media / 'boot.elf').read_bytes()
    validate_elf(elf, load_profile())
    pack = media / 'assets/RPK.BIN'
    roots = (0x40b500, *(0x40bac4 + 12 * i for i in range(5)),
             *(0x40bb00 + 12 * i for i in range(33)))
    names = [struct.unpack_from('<I', elf, root - 0xff000)[0] - 0xff000 for root in roots]
    selected = {elf[name:elf.index(b'\0', name)].decode('ascii') for name in names}
    assert len(selected) == 39
    with pack.open('rb') as archive:
        for row in read_elf_index(elf, pack.stat().st_size):
            if row.name in selected:
                archive.seek(row.offset)
                (tmp_path / Path(row.name).name).write_bytes(archive.read(row.size))
                selected.remove(row.name)
    assert not selected
    runtime = ROOT / 'upstream/runtime/runtime'
    output = tmp_path / 'voice'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
        '-fsanitize=undefined', '-fno-sanitize-recover=all',
        '-I', str(runtime / 'include'), '-I', str(runtime / 'src'), '-I', str(ROOT / 'native'),
        str(runtime / 'src/iop/at1_sequence_player.cpp'), str(runtime / 'src/iop/at1_ezmidi_bank.cpp'),
        str(ROOT / 'native/at1_native_lzr.cpp'), str(ROOT / 'tests/audio/ezmidi_sampled_voice_cpu.cpp'),
        '-o', str(output),
    ], check=True, timeout=120)
    subprocess.run([str(output), str(tmp_path)], check=True, timeout=30)
