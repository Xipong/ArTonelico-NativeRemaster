"""Exercise scoped EVD reads without game data or a Windows font backend."""
import hashlib
import os
from pathlib import Path
import shlex
import struct
import subprocess

import pytest


ROOT = Path(__file__).resolve().parents[1]
NATIVE = ROOT / 'native'
RUNTIME = ROOT / 'upstream/runtime/runtime'
HASH = lambda b: hashlib.sha256(b).digest()


@pytest.fixture(scope='module')
def build(tmp_path_factory):
    tmp = tmp_path_factory.mktemp('text-source-binding')
    evd = (struct.pack('<I', 2) + (bytes(20) + struct.pack('<I', 3) + bytes.fromhex('81400000')) * 2
           + bytes(12))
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
    for kind in ('normal', 'size'):
        if kind == 'size':
            struct.pack_into('<I', elf, 0x2e7d88 + 8, len(evd) + 1)
        digest = HASH(elf)
        (tmp / (kind + '.elf')).write_bytes(elf)
        payload = (b'AT1RU03\0' + digest
                   + bytes.fromhex('d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784')
                   + bytes.fromhex('d48a70e04ab8020748684f547d0bfe8f1b8307d4f6c4ca9690221479e41a353c')
                   + struct.pack('<I', 3))
        for event, ordinal in [(1, 0), (1, 1), (2, 0)]:
            offset = 28 + 28 * ordinal
            text = bytes.fromhex('845000')
            payload += (struct.pack('<6I', event, ordinal, offset, 3, len(text), len(evd))
                        + HASH(evd) + HASH(evd[offset:offset+3]) + evd + text)
        (tmp / (kind + '.at1ru')).write_bytes(payload + HASH(payload))
        (tmp / 'fixture_text_overlay.cpp').write_text(source.replace(retail_elf, digest.hex()))
        subprocess.run([
            *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
            '-ffunction-sections', '-fdata-sections', '-I' + str(tmp), '-I' + str(NATIVE),
            '-I' + str(RUNTIME / 'include'), ROOT / 'tests/text_source_binding_cpu.cpp',
            NATIVE / 'at1_story_controls.cpp', '-Wl,--gc-sections', '-o', tmp / kind,
        ], check=True, timeout=90)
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


def test_shipping_text_source_mirrors():
    for name, folder in [('at1_text_source.hpp', 'include'), ('at1_text_overlay.cpp', 'src'),
                         ('at1_text_bootstrap.cpp', 'src')]:
        assert (NATIVE / name).read_bytes() == (RUNTIME / folder / name).read_bytes()
