"""Opt-in private disc/source fixture. No retail bytes are checked in."""
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from install_rpk_assets import ARCHIVE_BYTES
import program_image
import artonelico_resources as ar
import asset_registry
import resource_profile


def source_unit(path, name, begin, end, digest):
    source = path.read_text()
    body = source[source.index(f'L_{begin:08X}:\n'):source.index(f'L_{end:08X}:\n')]
    assert hashlib.sha256(body.encode()).hexdigest() == digest
    labels = set(re.findall(r'^L_([0-9A-F]{8}):', body, re.M))
    assert not (set(re.findall(r'goto L_([0-9A-F]{8})', body)) - labels)
    cases = [(n, a) for n, a in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});', source) if a in labels]
    return f'void unit_{name}(Cpu&c,unsigned entry,unsigned depth){{switch(entry){{' + ''.join(f'case {n}:goto L_{a};' for n, a in cases) + 'default:throw std::runtime_error("unexpected entry");}\n' + body + 'throw std::runtime_error("fallthrough");}\n'


def test_real_b01_animation_timing(tmp_path):
    directory = os.environ.get('AT1_INSTALLED_GAME_DATA')
    aot = os.environ.get('AT1_SYSTEM_MENU_GENERATED')
    if not directory or not aot:
        pytest.skip('requires AT1_INSTALLED_GAME_DATA and AT1_SYSTEM_MENU_GENERATED')
    game_data, generated = Path(directory), Path(aot)
    elf = program_image.read_directory(game_data)
    profile = resource_profile.load_profile()
    resource_profile.validate_elf(elf, profile)
    roots = ar.read_elf_index(elf, ARCHIVE_BYTES)
    _, pack, _, _, members = next(row for row in asset_registry.fp_tables(elf, roots, profile)
                                  if row[1].name == 'fpack/B01.fp')
    path = game_data / 'assets/rpk' / pack.name
    assert path.stat().st_size == pack.size
    packed = path.read_bytes()
    assert hashlib.sha256(packed).hexdigest() == '8c302ac759073311d8482500670dbe7de5d2b523aa7bd8d9677a310e1b13e8a2'
    assets = []
    for member in members:
        if member.name.endswith('.hse.lzr'):
            data = ar.decompress_lzr(packed[member.sector * 2048:member.sector * 2048 + member.size], maximum_size=1 << 20)
            path = tmp_path / Path(member.name).name.removesuffix('.lzr')
            path.write_bytes(data)
            assets.append(path)
    assert len(assets) == 18
    header = 'namespace gen {\n' + source_unit(generated/'unit_000A.cpp', '000A', 0x12ae30, 0x12b000, 'efdf2fcec25561daa42a4c5573ec6125d967c9a97a402fa552108dc6f345658d') + source_unit(generated/'unit_0009.cpp', '0009', 0x125e80, 0x126328, 'f8a59fb8e84bb6b8e04d06d3ab70f3132cd4d275e84f7a17c52a63612538f3a4') + '}\n'
    (tmp_path/'animation_consumers.hpp').write_text(header)
    binary = tmp_path/'animation_timing'
    subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie', '-I'+str(tmp_path), '-I'+str(ROOT/'upstream/runtime/runtime/include'), '-I'+str(ROOT/'upstream/runtime/core/runtime/include'), '-I'+str(ROOT/'upstream/runtime/host'), '-I'+str(ROOT/'upstream/runtime/core/host'), str(ROOT/'tests/native_animation_timing.cpp'), '-o', str(binary)], check=True)
    for path in assets:
        subprocess.run([str(binary), str(path)], check=True, env={**os.environ, 'ASAN_OPTIONS':'detect_leaks=0'})
