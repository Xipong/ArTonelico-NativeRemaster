"""Real native pack/ISO9660/bootstrap tests. No game, card or focus changes.

Run under agent-storage with --basetemp="$AGENT_OUT_DIR/pytest".
"""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import pytest

P = Path(__file__).resolve().parents[1]
R = Path(os.environ.get('AT1_RUNTIME', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private/runtime-desktop-v2'))
spec = importlib.util.spec_from_file_location('build_game_data', P / 'tools/build_game_data.py')
gd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gd)


@pytest.fixture(scope='session')
def native(tmp_path_factory):
    out = tmp_path_factory.mktemp('native') / 'game-data-test'
    disc = R / 'runtime/src/disc.cpp'
    layout = [str(disc.with_name('at1_game_data_layout.cpp'))] if 'at1_game_data_layout.hpp' in disc.read_text() else []
    subprocess.run(['g++', '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-I' + str(P / 'native'), '-I' + str(R / 'runtime/include'), '-I' + str(R / 'host'),
                    str(P / 'tests/test_game_data_native.cpp'), str(P / 'native/at1_game_data_pak.cpp'),
                    str(disc), *layout, '-o', str(out)], check=True)
    return out


def run(native, mode, *args, ok=True):
    result = subprocess.run([str(native), mode, *map(str, args)], capture_output=True)
    assert result.returncode == (0 if ok else 1), result.stderr.decode(errors='replace')
    return result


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


def test_full_native_roundtrip_and_random_unaligned_reads(native, packed):
    source, pack, data, stats = packed
    result = json.loads(run(native, 'verify', pack, source).stdout)
    assert result['full_roundtrip_bytes'] == len(data)
    assert result['random_reads'] == 2048 and result['EOF_refused']
    assert stats['zero_blocks'] == 2 and stats['physical_bytes'] < len(data)
    reader = gd.PakReader(pack)
    try:
        assert reader.read(65535, 3) == data[65535:65538]
        assert reader.hashes()[1] == hashlib.sha256(data).hexdigest()
    finally:
        reader.close()
    for offset, length in [(0, 1), (65535, 3), (len(data) - 1, 1), (65536, 65536), (len(data), 0)]:
        assert run(native, 'dump', pack, offset, length).stdout == data[offset:offset + length]
    for offset, length in [(len(data), 1), (len(data) + 1, 0), (2**64 - 1, 2)]:
        run(native, 'dump', pack, offset, length, ok=False)
    startup = json.loads(run(native, 'probe', pack).stdout)
    assert startup['startup_reads'] == 2
    assert startup['startup_bytes'] == 128 + stats['index_bytes']
    run(native, 'cache', pack)


@pytest.mark.parametrize('kind', ['magic', 'version', 'width', 'sector', 'block', 'logical', 'count', 'index', 'data', 'reserved',
                                  'zero_offset', 'zero_crc', 'extent_gap', 'overlap', 'length', 'truncated_header', 'truncated_index',
                                  'truncated_data', 'trailing'])
def test_strict_native_and_python_header_index_failures(native, packed, kind):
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
    run(native, 'probe', pack, ok=False)
    with pytest.raises(ValueError): gd.PakReader(pack)


def test_post_open_truncation_is_hard_error(native, packed):
    source, pack, data, stats = packed
    assert json.loads(run(native, 'truncate', pack).stdout)['post_open_truncation_refused']


def test_crc_failure_is_error_not_silent_zero(native, packed):
    source, pack, data, stats = packed
    raw = bytearray(pack.read_bytes())
    raw[128 + stats['index_bytes'] + 7] ^= 1
    pack.write_bytes(raw)
    run(native, 'probe', pack) # startup is bounded metadata-only, not full hashing
    failed = run(native, 'dump', pack, 0, 10, ok=False)
    assert b'CRC mismatch' in failed.stderr and failed.stdout == b''


def test_real_production_disc_bootstrap_cdvd_and_auto_parent(native, retail_fixture, tmp_path):
    source, elf = retail_fixture
    root = make_payload(tmp_path, source, elf)
    for mode in ['disc', 'bootstrap']:
        result = json.loads(run(native, mode, root / 'disc.at1pak', root / 'boot.elf').stdout)
        assert result['boot_bytes'] == len(elf) and result['guest_boot_identity'] and result['cdvd_exact']
    run(native, 'bootstrap', 'auto', root / 'boot.elf')
    # Native suffix / family magic must never be accepted as a raw ISO fallback.
    bad = tmp_path / 'unknown.at1pak'
    bad.write_bytes(b'AT1PAK00' + source.read_bytes()[8:])
    run(native, 'bootstrap', bad, root / 'boot.elf', ok=False)
    run(native, 'bootstrap', tmp_path / 'missing.at1pak', root / 'boot.elf', ok=False)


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


def test_builder_atomic_publication_and_read_only_source(retail_fixture, tmp_path):
    source, elf = retail_fixture
    before = source.read_bytes(), source.stat().st_mtime_ns
    work = tmp_path / 'owned'; work.mkdir()
    destination = tmp_path / 'published'
    receipt = tmp_path / 'import-receipt.json'
    result = gd.build_game_data(source, destination, work, receipt)
    assert result['roundtrip_sha256'] == gd.ISO_SHA256
    assert gd.validate_game_data_dir(destination) == result['payload']
    assert (source.read_bytes(), source.stat().st_mtime_ns) == before
    assert not list(work.iterdir())
    with pytest.raises(ValueError, match='exists'):
        gd.build_game_data(source, destination, work, tmp_path / 'another.json')


def test_actual_runtime_elf_identity_remains_authority():
    host = (R / 'host/main.cpp').read_text()
    assert 'prepare_direct_disc(program, ps2::g_options.disc_path, args[0], why)' in host
    assert 'ps2::load_elf(loaded_bytes, entry)' in host
    assert 'ps2::at1_text::supports_elf(loaded_bytes)' in host
    assert 'ps2::at1_fastboot::session().bind_cold_boot(loaded_bytes' in host
    assert 'confirm-to-Start alias enabled (no automatic skip)' in host
