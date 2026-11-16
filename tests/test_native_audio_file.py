"""Actual ioman read audio/file seam; CPU fixtures are not live audio parity."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import struct
import sys

import pytest

P = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('audio_file_fixtures', P / 'tests/test_native_file_io.py')
assert spec is not None and spec.loader is not None
shared = importlib.util.module_from_spec(spec)
spec.loader.exec_module(shared)
R = shared.RUNTIME


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    return shared.compile_fixture(tmp_path_factory, 'native-audio-file', 'native_audio_file_cpu.cpp',
                                  [R / 'src/iop/io.cpp', R / 'src/iop/libs.cpp'])


@pytest.fixture
def payload(tmp_path):
    root = tmp_path / 'audio file seam данные'
    root.mkdir()
    # Larger than the unchanged 2 MiB IOP allocation limit, unaligned to the
    # pack's blocks and with a sparse interior block. No original asset bytes.
    length, start = (2 << 20) + 37, 31 * shared.game_data.SECTOR
    data = bytearray(34 * shared.game_data.BLOCK)
    data[start:start + length] = bytes((i * 13 + i // 257) & 255 for i in range(length))
    data[3 * shared.game_data.BLOCK:4 * shared.game_data.BLOCK] = bytes(shared.game_data.BLOCK)
    pvd = memoryview(data)[16 * shared.game_data.SECTOR:17 * shared.game_data.SECTOR]
    pvd[:7] = b'\x01CD001\x01'
    struct.pack_into('<I', pvd, 80, len(data) // shared.game_data.SECTOR)
    record = shared.record(b'\0', 20, shared.game_data.SECTOR, True)
    pvd[156:156 + len(record)] = record
    directory = (record + shared.record(b'\1', 20, shared.game_data.SECTOR, True)
                 + shared.record('DATA.BIN;1', 31, length) + shared.record('EMPTY.BIN;1', 31, 0))
    data[20 * shared.game_data.SECTOR:20 * shared.game_data.SECTOR + len(directory)] = directory
    image, pack, expected = root / 'source.iso', root / 'disc.at1pak', root / 'expected.bin'
    image.write_bytes(data)
    expected.write_bytes(data[start:start + length])
    shared.game_data.write_pak(image, pack)
    return image, pack, expected


@pytest.mark.parametrize('mode', ['native', 'legacy'])
def test_registered_audio_file_read_publication_and_state(executable, payload, mode):
    image, pack, expected = payload
    result = shared.run(executable, 'audio-file-' + mode, pack if mode == 'native' else image, expected)
    assert result['transfers'] == 34 and result['state_bytes'] == 37


def test_registered_audio_file_legacy_short_and_failed_read_padding(executable, payload):
    image, _, expected = payload
    shared.run(executable, 'audio-file-short', image, expected)


@pytest.mark.parametrize('failure', ['crc', 'truncated'])
def test_registered_audio_file_failed_staging_is_not_published(executable, payload, failure):
    _, pack, expected = payload
    if failure == 'crc':
        raw = bytearray(pack.read_bytes())
        offset, size, _ = struct.unpack_from('<QII', raw, 128 + 4 * 16)
        assert size == shared.game_data.BLOCK
        raw[offset] ^= 1
        pack.write_bytes(raw)
    shared.run(executable, 'audio-file-' + failure, pack, expected)


def test_read_only_retail_audio_import_boundaries():
    """Optional real-data audit: source imports/calls, NOT playback acceptance."""
    source = os.environ.get('AT1_AUDIO_SOURCE_PAK')
    if not source:
        pytest.skip('AT1_AUDIO_SOURCE_PAK selects a read-only retail PAK for the source audit')
    path = Path(source)
    before = (path.stat().st_size, path.stat().st_mtime_ns)
    sys.path.insert(0, str(P / 'tools'))
    try:
        import artonelico_resources as ar
        elf = (P / 'game-data/boot.elf').read_bytes()
        assert hashlib.sha256(elf).hexdigest() == shared.game_data.ELF_SHA256
        pak = shared.game_data.PakReader(path)
        try:
            pvd = pak.read(16 * 2048, 2048)
            sector, size = struct.unpack_from('<I', pvd, 158)[0], struct.unpack_from('<I', pvd, 166)[0]
            assert size <= 1 << 20
            raw = pak.read(sector * 2048, size)
            records, at = [], 0
            while at < len(raw):
                n = raw[at]
                if not n:
                    at = (at // 2048 + 1) * 2048
                    continue
                rec = raw[at:at + n]
                assert n >= 34 and 33 + rec[32] <= n
                records.append((rec[33:33 + rec[32]], struct.unpack_from('<I', rec, 2)[0],
                                struct.unpack_from('<I', rec, 10)[0]))
                at += n
            _, rpk_sector, rpk_size = next(x for x in records if x[0] == b'RPK.BIN;1')
            parent = next(e for e in ar.read_elf_index(elf, rpk_size) if e.name == 'fpack/modules.fp')
            modules = []
            for name, digest in [
                ('cri_adxi', '0ec1993f5aaeda6e0c2cc2a1ba062d6b05b0386a0d5bb815757a17df701e3127'),
                ('libsd', 'dd593d288fe2f801a991a5822382e3f756f5078b72a5008e85fbd6d37fd73300'),
                ('modhsyn', '0354347511809229a7d0adc95aa036e239f896d842226dbdfa3c22c7b0e0fe56'),
                ('modmidi', 'f0717f917fed5f4700ad6d8ddf29c2da5d35e9f4b4a8b7a3919a709f553477b2'),
                ('ezmidi', 'a5019b526ab8768798f2f1ba98eee54d6c03ac02e693ce15d4d62bfa1025b56b'),
            ]:
                member = f'modules/{name}.irx.lzr'
                off = elf.index(member.encode() + b'\0')
                va = next(v + off - o for o, v, s in ar.elf_segments(elf) if o <= off < o + s)
                refs = [m.start() for m in re.finditer(re.escape(struct.pack('<I', va)), elf) if m.start() % 4 == 0]
                assert len(refs) == 1
                _, sector, size = struct.unpack_from('<III', elf, refs[0])
                assert sector * 2048 + size <= parent.size and size <= 1 << 20
                data = ar.decompress_lzr(pak.read(rpk_sector * 2048 + parent.offset + sector * 2048, size))
                assert hashlib.sha256(data).hexdigest() == digest
                imports, stubs = {}, {}
                for off in range(0, len(data) - 20, 4):
                    if data[off:off + 4] != b'\0\0\xe0A':
                        continue
                    library = data[off + 12:off + 20].split(b'\0')[0].decode('ascii')
                    indices, stub = [], off + 20
                    while stub + 8 <= len(data):
                        a, b = struct.unpack_from('<II', data, stub)
                        if a != 0x03e00008 or b & 0xffff0000 != 0x24000000:
                            break
                        indices.append(b & 65535)
                        stubs[(library, b & 65535)] = stub
                        stub += 8
                    assert library not in imports
                    imports[library] = indices
                item = {'member': member, 'bytes': len(data), 'sha256': digest, 'imports': imports}
                if name == 'ezmidi':
                    assert {4, 5, 6, 8} <= set(imports['ioman'])
                    # IRX .text vaddr is zero; authenticate the segment mapping
                    # before treating JAL targets as links to import stubs.
                    segments = ar.elf_segments(data)
                    stub = stubs['ioman', 6]
                    target = next(v + stub - o for o, v, s in segments if o <= stub < o + s)
                    shoff = struct.unpack_from('<I', data, 32)[0]
                    width, count = struct.unpack_from('<HH', data, 46)
                    assert width >= 40 and shoff + width * count <= len(data)
                    executable = []
                    for i in range(count):
                        _, kind, flags, _, at, size = struct.unpack_from('<6I', data, shoff + i * width)
                        if kind == 1 and flags & 4:  # SHT_PROGBITS / SHF_EXECINSTR
                            assert at + size <= len(data)
                            executable.append((at, size))
                    assert any(at <= stub < at + size for at, size in executable)
                    calls = [off for at, size in executable for off in range(at, at + size - 3, 4)
                             if struct.unpack_from('<I', data, off)[0] == 0x0c000000 | (target >> 2)]
                    assert calls, 'EZMIDI has no actual JAL to its ioman read import'
                    item['ioman_read_call_file_offsets'] = calls
                    item['ioman_read_stub_file_offset'] = stub
                modules.append(item)
        finally:
            pak.close()
    finally:
        sys.path.remove(str(P / 'tools'))
    assert before == (path.stat().st_size, path.stat().st_mtime_ns)
    report = {'scope': 'read-only static retail imports/call sites; no module execution or audio parity',
              'source_size_mtime_unchanged': True, 'modules': modules}
    output = os.environ.get('AGENT_OUT_DIR')
    if output:
        (Path(output) / 'audio-file-source-audit.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({'modules': len(modules), 'ezmidi_ioman_read_calls': modules[-1]['ioman_read_call_file_offsets'],
                      'source_size_mtime_unchanged': True}))
