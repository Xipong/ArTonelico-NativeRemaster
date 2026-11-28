"""Exercise scoped EVD reads without game data or a Windows font backend."""
import hashlib
import os
from pathlib import Path
import shlex
import struct
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[2]
NATIVE = ROOT / 'native'
RUNTIME = ROOT / 'upstream/runtime/runtime'
HASH = lambda b: hashlib.sha256(b).digest()
RPK = bytes.fromhex('d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784')
INDEX = bytes.fromhex('d48a70e04ab8020748684f547d0bfe8f1b8307d4f6c4ca9690221479e41a353c')
TEXT = bytes.fromhex('845000')  # ABI fixture, not translation.


def evd_of(count):
    return (struct.pack('<I', count) + (bytes(20) + struct.pack('<I', 3) + bytes.fromhex('81400000')) * count
            + bytes(12))


def compact_payload(digest, events, rows):
    out = bytearray(b'AT1RU04\0' + digest + RPK + INDEX + struct.pack('<2I', len(rows), len(events)))
    for event, evd in events:
        out += struct.pack('<2I', event, len(evd)) + HASH(evd) + evd
    for event, ordinal, replacement in rows:
        out += struct.pack('<5I', event, ordinal, 28 + 28 * ordinal, 3, len(replacement)) + HASH(b'\x81\x40\0') + replacement
    return out


@pytest.fixture(scope='module')
def build(tmp_path_factory):
    tmp = tmp_path_factory.mktemp('text-source-binding')
    evd = evd_of(2)
    elf = bytearray(0x545ef0 + 4558)
    struct.pack_into('<III', elf, 0x2e7d88, 0x100000, 0x123, len(evd))
    struct.pack_into('<III', elf, 0x2e7d94, 0x100020, 0x876, len(evd))
    for i in range(2, 2805):
        struct.pack_into('<I', elf, 0x2e7d88 + i * 12, 0x100040)
    elf[0x1000:0x100c] = b'Event/1.evd\0'
    elf[0x1020:0x102c] = b'Event/2.evd\0'

    # Pinned constants for each synthetic ELF are compiled into the fixture.
    # Only the ELF digest token is replaced; all production admission and read
    # code, the archive/catalog binding and package checksum run unmodified.
    retail_elf = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    source = (NATIVE / 'at1_text_overlay.cpp').read_text()
    assert source.count(retail_elf) == 1
    (tmp / 'event').write_bytes(evd)
    for kind in ('normal', 'size', 'large'):
        if kind == 'large':
            evd = evd_of(16384)
            (tmp / 'large-event').write_bytes(evd)
        struct.pack_into('<I', elf, 0x2e7d88 + 8, len(evd))
        struct.pack_into('<I', elf, 0x2e7d94 + 8, len(evd))
        if kind == 'size':
            struct.pack_into('<I', elf, 0x2e7d88 + 8, len(evd) + 1)
        digest = HASH(elf)
        (tmp / (kind + '.elf')).write_bytes(elf)
        if kind == 'large':
            identities = [(event, ordinal) for event in (1, 2) for ordinal in range(16384)]
            payload = compact_payload(digest, [(1, evd), (2, evd)], [(*identity, TEXT) for identity in identities])
            # Keep a valid layout but make the canonical guest pool overflow.
            expanded = TEXT[:2] * 64 + b'\0'
            oversize = compact_payload(digest, [(1, evd), (2, evd)], [(*identity, expanded) for identity in identities[:27000]])
            (tmp / 'too-much-text.at1ru').write_bytes(oversize + HASH(oversize))
        else:
            payload = b'AT1RU03\0' + digest + RPK + INDEX + struct.pack('<I', 3)
            for event, ordinal in [(1, 0), (1, 1), (2, 0)]:
                offset = 28 + 28 * ordinal
                payload += (struct.pack('<6I', event, ordinal, offset, 3, len(TEXT), len(evd))
                            + HASH(evd) + HASH(evd[offset:offset+3]) + evd + TEXT)
        (tmp / (kind + '.at1ru')).write_bytes(payload + HASH(payload))
        (tmp / 'fixture_text_overlay.cpp').write_text(source.replace(retail_elf, digest.hex()))
        command = [
            *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
            '-ffunction-sections', '-fdata-sections', '-I' + str(tmp), '-I' + str(NATIVE),
            '-I' + str(RUNTIME / 'include'), ROOT / 'tests/ui/text_source_binding_cpu.cpp',
            NATIVE / 'at1_story_controls.cpp', '-Wl,--gc-sections', '-o', tmp / kind,
        ]
        if os.environ.get('AT1_TEXT_SANITIZE') == '1':
            command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                        '-fno-omit-frame-pointer', '-no-pie']
        subprocess.run(command, check=True, timeout=90)
    (tmp / 'wrong.elf').write_bytes(elf[:-1])
    (tmp / 'wrong.at1ru').write_bytes(payload + bytes(32))
    return tmp


@pytest.mark.parametrize('mode', ['valid', 'drift', 'unreadable', 'size', 'elf', 'checksum',
                                  'named', 'named-drift', 'named-size', 'named-unreadable', 'unsplit'])
def test_scoped_rpk_binding(build, mode):
    kind = 'size' if mode == 'size' else 'normal'
    result = subprocess.run([build / kind, mode,
                             build / ('wrong.at1ru' if mode == 'checksum' else kind + '.at1ru'),
                             build / ('wrong.elf' if mode == 'elf' else kind + '.elf'), build / 'event'],
                            check=True, text=True, capture_output=True, timeout=10)
    assert result.stdout.strip() == 'PASS ' + mode


def test_guest_byte_validation_and_ram_boundaries(build):
    result = subprocess.run([build / 'normal', 'guest-bytes', build / 'normal.at1ru',
                             build / 'normal.elf', build / 'event'],
                            check=True, text=True, capture_output=True, timeout=10)
    assert result.stdout.strip() == 'PASS guest-bytes'


@pytest.mark.parametrize(('payload_name', 'mode'), [
    ('large', 'large'), ('too-much-text', 'compact-refusal:session text blob bound'),
])
def test_compact_host_row_and_guest_pool_bounds(build, payload_name, mode):
    result = subprocess.run([build / 'large', mode, build / (payload_name + '.at1ru'),
                             build / 'large.elf', build / 'large-event'],
                            check=True, text=True, capture_output=True, timeout=20)
    assert result.stdout.strip() == 'PASS ' + mode


def test_compact_v4_source_and_layout_guards(build):
    digest = HASH((build / 'normal.elf').read_bytes())
    evd = (build / 'event').read_bytes()
    events = [(1, evd), (2, evd)]
    rows = [(1, 0, TEXT), (2, 0, TEXT), (1, 1, TEXT)]
    valid = compact_payload(digest, events, rows)
    row_start = 112 + 2 * (40 + len(evd))
    bad_digest = bytearray(valid)
    bad_digest[120] ^= 1
    bad_row_digest = bytearray(valid)
    bad_row_digest[row_start + 20] ^= 1
    bad_span = bytearray(valid)
    struct.pack_into('<I', bad_span, row_start + 8, 29)
    bad_evd_size = bytearray(valid)
    struct.pack_into('<I', bad_evd_size, 116, (1 << 20) + 1)
    altered_evd = bytearray(evd)
    altered_evd[4] ^= 1  # EVD metadata outside any translated source span.
    for payload, mode in [
        (valid, 'valid'),
        (bad_digest, 'compact-refusal:V4 event table source hash drift'),
        (bad_evd_size, 'compact-refusal:V4 event table field bound'),
        (compact_payload(digest, [(1, altered_evd), (2, evd)], rows), 'compact-refusal:actual RPK EVD source drift'),
        (compact_payload(digest, [(1, evd)] * 2, rows), 'compact-refusal:duplicate V4 event table identity'),
        (compact_payload(digest, events, [(3, 0, TEXT), *rows[1:]]), 'compact-refusal:V4 target event absent from table'),
        (compact_payload(digest, events, [(1, 0, TEXT), (1, 1, TEXT)]), 'compact-refusal:unreferenced V4 event table entry'),
        (compact_payload(digest, events, [rows[0], rows[1], rows[0]]), 'compact-refusal:duplicate target identity'),
        (bad_row_digest, 'compact-refusal:source identity hash drift'),
        (bad_span, 'compact-refusal:target span identity drift'),
        (compact_payload(digest, events, [(1, 0, b'CR' * 20 + b'\0'), *rows[1:]]), 'compact-refusal:native line capacity'),
        (compact_payload(digest, events, [(1, 0, b'SP00\0'), *rows[1:]]), 'compact-refusal:unsupported geometry/control'),
        (valid + b'\0', 'compact-refusal:package EOF/trailing bytes'),
    ]:
        path = build / 'compact.at1ru'
        path.write_bytes(payload + HASH(payload))
        result = subprocess.run([build / 'normal', mode, path, build / 'normal.elf', build / 'event'],
                                check=True, text=True, capture_output=True, timeout=10)
        assert result.stdout.strip() == 'PASS ' + mode


def test_shipping_text_source_ownership():
    name = 'at1_text_source.hpp'
    assert (NATIVE / name).is_file()
    assert not (RUNTIME / 'include' / name).exists()
    cmake = (RUNTIME.parent / 'CMakeLists.txt').read_text()
    assert '${AT1_NATIVE_SOURCE_DIR}/' + name in cmake
    for name in ('at1_text_overlay.cpp', 'at1_text_bootstrap.cpp'):
        assert (NATIVE / name).is_file()
        assert not (RUNTIME / 'src' / name).exists()
        assert '${AT1_NATIVE_SOURCE_DIR}/' + name in cmake
