"""Offline PAK import and validation. No runtime or original assets.

Run under agent-storage with --basetemp="$AGENT_OUT_DIR/pytest".
"""
from contextlib import closing
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
from types import SimpleNamespace
import pytest

P = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('build_game_data', P / 'tools/build_game_data.py')
gd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gd)


@pytest.fixture
def packed(tmp_path):
    source = tmp_path / 'source.iso'
    data = (bytes(range(256)) * 256 + bytes(gd.BLOCK) + b'x' * gd.BLOCK + bytes(gd.BLOCK)
            + b'y' * gd.BLOCK + bytes(range(256)) * 8)
    source.write_bytes(data)
    pack = tmp_path / 'disc.at1pak'
    stats = gd.write_pak(source, pack)
    return source, pack, data, stats


def record(name, lba, size, directory=False):
    name = name.encode('ascii') if isinstance(name, str) else name
    width = 33 + len(name) + ((33 + len(name)) % 2)
    r = bytearray(width)
    r[0] = width
    struct.pack_into('<I', r, 2, lba)
    struct.pack_into('>I', r, 6, lba)
    struct.pack_into('<I', r, 10, size)
    struct.pack_into('>I', r, 14, size)
    r[25] = 2 if directory else 0
    r[32] = len(name)
    r[33:33 + len(name)] = name
    return r


@pytest.fixture
def retail_fixture(tmp_path, monkeypatch):
    data = bytearray(6 * gd.BLOCK)
    elf = b'\x7fELF\x01\x01\x01' + bytes(11) + b'\x08\0' + bytes(32) + b'fixture EE bytes' * 100
    cnf = (f'BOOT2 = {gd.BOOT_PROGRAM}\r\nVER = 1.00\r\n').encode()
    pvd = memoryview(data)[16 * 2048:17 * 2048]
    pvd[:7] = b'\x01CD001\x01'
    struct.pack_into('<I', pvd, 80, len(data) // 2048)
    root = record(b'\0', 20, 2048, True)
    pvd[156:156 + len(root)] = root
    directory = root + record(b'\1', 20, 2048, True) + record('SYSTEM.CNF;1', 21, len(cnf)) + record('SLPS_256.04;1', 32, len(elf))
    data[20 * 2048:20 * 2048 + len(directory)] = directory
    data[21 * 2048:21 * 2048 + len(cnf)] = cnf
    data[32 * 2048:32 * 2048 + len(elf)] = elf
    iso = tmp_path / 'source.iso'
    iso.write_bytes(data)
    monkeypatch.setattr(gd, 'ISO_BYTES', len(data))
    monkeypatch.setattr(gd, 'ISO_SHA256', hashlib.sha256(data).hexdigest())
    monkeypatch.setattr(gd, 'ELF_SHA256', hashlib.sha256(elf).hexdigest())
    return iso, elf


def make_payload(tmp_path, source, elf):
    root = tmp_path / 'game data с пробелами'
    root.mkdir()
    (root / 'boot.elf').write_bytes(elf)
    gd.write_pak(source, root / 'disc.at1pak')
    manifest = {'schema': 1, 'kind': 'at1-native-game-data', 'format': 'AT1PAK01', 'sector_bytes': gd.SECTOR,
                'block_bytes': gd.BLOCK, 'logical_bytes': gd.ISO_BYTES, 'source_sha256': gd.ISO_SHA256,
                'boot_program': gd.BOOT_PROGRAM, 'files': [
                    {'path': n, 'size': (root / n).stat().st_size, 'sha256': gd.sha_file(root / n)}
                    for n in ['boot.elf', 'disc.at1pak']]}
    (root / 'manifest.json').write_text(json.dumps(manifest))
    return root


def test_offline_pak_roundtrip_and_unaligned_reads(packed):
    _, pack, data, stats = packed
    assert stats['zero_blocks'] == 2 and stats['physical_bytes'] < len(data)
    with closing(gd.PakReader(pack)) as reader:
        for offset, length in [(0, 1), (65535, 3), (len(data) - 1, 1), (65536, 65536), (len(data), 0)]:
            assert reader.read(offset, length) == data[offset:offset + length]
        assert reader.hashes()[1] == hashlib.sha256(data).hexdigest()


@pytest.mark.parametrize('kind', ['magic', 'version', 'width', 'sector', 'block', 'logical', 'count', 'index', 'data', 'reserved',
                                  'zero_offset', 'zero_crc', 'extent_gap', 'overlap', 'length', 'truncated_header', 'truncated_index',
                                  'truncated_data', 'trailing'])
def test_strict_offline_pak_header_index_failures(packed, kind):
    source, pack, data, stats = packed
    raw = bytearray(pack.read_bytes())
    changes = {'version': (8, '<I', 2), 'width': (12, '<I', 64), 'sector': (16, '<I', 512),
               'block': (20, '<I', 131072), 'logical': (24, '<Q', 2**64 - 1), 'count': (32, '<Q', 2**60),
               'index': (40, '<Q', 0), 'data': (48, '<Q', len(raw) + 1),
               'zero_offset': (144, '<Q', 1), 'zero_crc': (156, '<I', 1),
               'extent_gap': (128, '<Q', 100000), 'overlap': (160, '<Q', 224), 'length': (136, '<I', 1)}
    if kind in changes:
        at, fmt, value = changes[kind]
        struct.pack_into(fmt, raw, at, value)
    elif kind == 'magic': raw[:8] = b'AT1PAK00'
    elif kind == 'reserved': raw[127] = 1
    elif kind == 'truncated_header': raw = raw[:100]
    elif kind == 'truncated_index': raw = raw[:130]
    elif kind == 'truncated_data': raw = raw[:-1]
    elif kind == 'trailing': raw += b'!'
    pack.write_bytes(raw)
    with pytest.raises(ValueError): gd.PakReader(pack)


def test_offline_pak_crc_failure_is_not_silently_zeroed(packed):
    _, pack, _, stats = packed
    raw = bytearray(pack.read_bytes())
    raw[128 + stats['index_bytes'] + 7] ^= 1
    pack.write_bytes(raw)
    with closing(gd.PakReader(pack)) as reader, pytest.raises(ValueError, match='CRC'):
        reader.read(0, 10)


def test_exporter_validation_hashes_exact_portable_roster(retail_fixture, tmp_path):
    source, elf = retail_fixture
    root = make_payload(tmp_path, source, elf)
    validated = gd.validate_game_data_dir(root)
    assert validated == {'schema': 1, 'logical_bytes': gd.ISO_BYTES, 'files': [
        {'path': n, 'size': (root / n).stat().st_size, 'sha256': gd.sha_file(root / n)}
        for n in ['boot.elf', 'disc.at1pak', 'manifest.json']]}
    assert b'/home/' not in (root / 'manifest.json').read_bytes()


@pytest.mark.parametrize('kind', ['extra', 'missing', 'symlink', 'prototype', 'manifest_geometry', 'unknown_manifest',
                                  'duplicate_json', 'fake_hash', 'stored_source_digest', 'data_crc', 'boot_differs_from_disc'])
def test_exporter_validation_refuses_manifest_payload_drift(retail_fixture, tmp_path, kind):
    source, elf = retail_fixture
    root = make_payload(tmp_path, source, elf)
    m = json.loads((root / 'manifest.json').read_bytes())
    if kind == 'extra': (root / 'extra.txt').write_text('no')
    elif kind == 'missing': (root / 'boot.elf').unlink()
    elif kind == 'symlink':
        (root / 'boot.elf').unlink(); (root / 'boot.elf').symlink_to(source)
    elif kind == 'prototype': (root / 'boot.elf').write_bytes(elf + b'prototype')
    elif kind == 'manifest_geometry': m['logical_bytes'] = True
    elif kind == 'unknown_manifest': m['external_iso'] = 'C:/not portable.iso'
    elif kind == 'duplicate_json':
        (root / 'manifest.json').write_text('{"schema":1,"schema":1}')
    elif kind == 'fake_hash': m['files'][0]['sha256'] = '0' * 64
    elif kind == 'boot_differs_from_disc':
        # Same hash pin cannot bless a different actual external boot buffer.
        (root / 'boot.elf').write_bytes(bytes(len(elf)))
    else:
        raw = bytearray((root / 'disc.at1pak').read_bytes())
        if kind == 'stored_source_digest': raw[56] ^= 1
        else: raw[-1] ^= 1
        (root / 'disc.at1pak').write_bytes(raw)
    if kind not in {'duplicate_json'}:
        (root / 'manifest.json').write_text(json.dumps(m))
    with pytest.raises((ValueError, KeyError)):
        gd.validate_game_data_dir(root)


def test_builder_atomic_publication_and_read_only_source(retail_fixture, tmp_path, monkeypatch):
    source, elf = retail_fixture
    before = source.read_bytes(), source.stat().st_mtime_ns
    work = tmp_path / 'owned'; work.mkdir()
    destination = tmp_path / 'published'
    receipt = tmp_path / 'import-receipt.json'
    monkeypatch.setattr(gd.shutil, 'disk_usage', lambda _: SimpleNamespace(free=gd.ISO_BYTES + gd.RESERVE))
    result = gd.build_game_data(source, destination, work, receipt)
    assert result['roundtrip_sha256'] == gd.ISO_SHA256
    assert gd.validate_game_data_dir(destination) == result['payload']
    assert (source.read_bytes(), source.stat().st_mtime_ns) == before
    assert not list(work.iterdir())
    with pytest.raises(ValueError, match='exists'):
        gd.build_game_data(source, destination, work, tmp_path / 'another.json')


def test_builder_refuses_free_space_below_required_reserve(retail_fixture, tmp_path, monkeypatch):
    source, _ = retail_fixture
    work = tmp_path / 'owned'; work.mkdir()
    destination = tmp_path / 'published'
    receipt = tmp_path / 'import-receipt.json'
    monkeypatch.setattr(gd.shutil, 'disk_usage', lambda _: SimpleNamespace(free=gd.ISO_BYTES + gd.RESERVE - 1))
    with pytest.raises(ValueError, match='insufficient free space.*10 GiB reserve'):
        gd.build_game_data(source, destination, work, receipt)
    assert not destination.exists() and not receipt.exists() and not list(work.iterdir())


def test_actual_runtime_elf_identity_remains_authority():
    host = (P / 'upstream/runtime/host/main.cpp').read_text()
    assert 'prepare_direct_disc(program, ps2::g_options.disc_path, args[0], why)' in host
    assert 'ps2::load_elf(loaded_bytes, entry)' in host
    assert 'ps2::at1_text::supports_elf(loaded_bytes)' in host
    assert 'ps2::at1_fastboot::session().bind_cold_boot(loaded_bytes' in host
    assert 'confirm-to-Start alias enabled (no automatic skip)' in host
