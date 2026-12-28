"""Exercise scoped EVD reads against the bundled ELF and controlled event data."""
import hashlib
import os
from pathlib import Path
import shlex
import struct
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[2]
ELF = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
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
def probe(tmp_path_factory):
    tmp = tmp_path_factory.mktemp('text-source-binding')
    command = [
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
        '-ffunction-sections', '-fdata-sections', '-I' + str(NATIVE), '-I' + str(RUNTIME / 'include'), '-I' + str(RUNTIME.parent / 'core/runtime/include'),
        ROOT / 'tests/ui/text_source_binding_cpu.cpp', NATIVE / 'at1_story_controls.cpp',
        '-Wl,--gc-sections', '-o', tmp / 'probe',
    ]
    if os.environ.get('AT1_TEXT_SANITIZE') == '1':
        command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-fno-omit-frame-pointer', '-no-pie']
    subprocess.run(command, check=True, timeout=90)
    return tmp


@pytest.fixture(scope='module')
def build(probe):
    if not ELF.is_file() and 'AT1_ELF' not in os.environ:
        pytest.skip('set AT1_ELF to the Japanese retail executable')
    tmp = probe
    elf = ELF.read_bytes()
    digest = HASH(elf)
    evd = evd_of(2)
    normal = compact_payload(digest, [(1, evd), (2, evd)], [(1, 0, TEXT), (1, 1, TEXT), (2, 0, TEXT)])
    (tmp / 'event').write_bytes(evd)
    (tmp / 'normal.at1ru').write_bytes(normal + HASH(normal))
    (tmp / 'wrong.at1ru').write_bytes(normal + bytes(32))
    (tmp / 'wrong.elf').write_bytes(elf[:-1])

    evd = evd_of(16384)
    (tmp / 'large-event').write_bytes(evd)
    identities = [(event, ordinal) for event in (1, 2) for ordinal in range(16384)]
    expanded = TEXT[:2] * 64 + b'\0'
    for name, rows, replacement in [('large', identities, TEXT), ('too-much-text', identities[:27000], expanded)]:
        payload = compact_payload(digest, [(1, evd), (2, evd)], [(*identity, replacement) for identity in rows])
        (tmp / (name + '.at1ru')).write_bytes(payload + HASH(payload))

    return tmp


@pytest.mark.parametrize('mode', ['valid', 'missing', 'elf', 'checksum',
                                  'named', 'named-drift', 'named-size', 'named-unreadable'])
def test_scoped_rpk_binding(build, mode):
    result = subprocess.run([build / 'probe', mode,
                             build / ('wrong.at1ru' if mode == 'checksum' else 'normal.at1ru'),
                             (build / 'wrong.elf' if mode == 'elf' else ELF), build / 'event'],
                            check=True, text=True, capture_output=True, timeout=10)
    assert result.stdout.strip() == 'PASS ' + mode


def test_guest_byte_validation_and_ram_boundaries(probe):
    result = subprocess.run([probe / 'probe', 'guest-bytes'],
                            check=True, text=True, capture_output=True, timeout=10)
    assert result.stdout.strip() == 'PASS guest-bytes'


@pytest.mark.parametrize(('payload_name', 'mode'), [
    ('large', 'large'), ('too-much-text', 'compact-refusal:session text blob bound'),
])
def test_compact_host_row_and_guest_pool_bounds(build, payload_name, mode):
    result = subprocess.run([build / 'probe', mode, build / (payload_name + '.at1ru'),
                             ELF, build / 'large-event'],
                            check=True, text=True, capture_output=True, timeout=20)
    assert result.stdout.strip() == 'PASS ' + mode


def test_compact_v4_source_and_layout_guards(build):
    digest = HASH(ELF.read_bytes())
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
        result = subprocess.run([build / 'probe', mode, path, ELF, build / 'event'],
                                check=True, text=True, capture_output=True, timeout=10)
        assert result.stdout.strip() == 'PASS ' + mode
