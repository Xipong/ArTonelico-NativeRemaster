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
from extract_native_audio_modules import PakReader, root_files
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
    inputs = [os.environ.get(k) for k in ('AT1_ELF', 'AT1_SYSTEM_MENU_GENERATED', 'AT1_ANIMATION_PAK')]
    if not all(inputs):
        pytest.skip('requires private AT1_ELF, AT1_SYSTEM_MENU_GENERATED and AT1_ANIMATION_PAK')
    elf_path, generated, pak_path = map(Path, inputs)
    elf = elf_path.read_bytes()
    profile = resource_profile.load_profile()
    resource_profile.validate_elf(elf, profile)
    pak = PakReader(pak_path)
    try:
        assert pak.logical_bytes == 3783163904
        assert pak.source_sha256 == 'e35baa27f64b60f05e9abb532b89fce19aedc1a3466c0d5329c77359bcc8cb0e'
        files = root_files(pak)
        at, size, directory = files['SLPS_256.04']
        assert not directory and pak.read(at, size) == elf
        rpk_at, rpk_size, directory = files['RPK.BIN']
        assert not directory
        roots = ar.read_elf_index(elf, rpk_size)
        selected = [row for row in asset_registry.fp_tables(elf, roots, profile) if row[1].name == 'fpack/B01.fp']
        assert len(selected) == 1
        _, root, _, _, members = selected[0]
        packed = pak.read(rpk_at + root.sector * 2048, root.size)
        assert hashlib.sha256(packed).hexdigest() == '8c302ac759073311d8482500670dbe7de5d2b523aa7bd8d9677a310e1b13e8a2'
        assets = []
        for member in members:
            if member.name.endswith('.hse.lzr'):
                data = ar.decompress_lzr(packed[member.sector * 2048:member.sector * 2048 + member.size], maximum_size=1 << 20)
                path = tmp_path / Path(member.name).name.removesuffix('.lzr')
                path.write_bytes(data)
                assets.append(path)
        assert len(assets) == 18
    finally:
        pak.close()
    header = 'namespace gen {\n' + source_unit(generated/'unit_000A.cpp', '000A', 0x12ae30, 0x12b000, '5c2e78e67dabb98286183d2f50a3ff39e01ec066c3a52eb34f01bf7ed8e478d0') + source_unit(generated/'unit_0009.cpp', '0009', 0x125e80, 0x126328, 'a3a1c2c3694f75eebcb7089e7234cb16eca793e6243ed6f87a576eddbc78957f') + '}\n'
    (tmp_path/'animation_consumers.hpp').write_text(header)
    binary = tmp_path/'animation_timing'
    subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie', '-I'+str(tmp_path), '-I'+str(ROOT/'upstream/runtime/runtime/include'), '-I'+str(ROOT/'upstream/runtime/host'), str(ROOT/'tests/native_animation_timing.cpp'), '-o', str(binary)], check=True)
    for path in assets:
        subprocess.run([str(binary), str(path)], check=True, env={**os.environ, 'ASAN_OPTIONS':'detect_leaks=0'})
