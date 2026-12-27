"""Retail opening: sharing an authenticated EVD must not authenticate its later rows."""
import hashlib
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys

import pytest
from native_fixture_build import runtime_core


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests'))
from retail_test_inputs import private_path

STORY = ROOT / 'localization/ru-opening/opening.at1ru'
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
RPK = private_path('retail-files/RPK.BIN', 'AT1_RPK')
HEADER = struct.Struct('<8s32s32s32sI')
ROW = struct.Struct('<6I32s32s')


def run(exe, package):
    # Empty edit path: configure validates the package, not a stale sidecar binding.
    return subprocess.run([exe, 'story-edits', package, ELF, RPK, ''],
                          capture_output=True, timeout=60)


def check_admission(exe, tmp):
    package = STORY.read_bytes()
    cursor = HEADER.size
    expected = bytearray()
    seen = set()
    repeated = {}
    for _ in range(HEADER.unpack_from(package)[-1]):
        event, ordinal, _, _, text_len, evd_len, _, _ = ROW.unpack_from(package, cursor)
        text = cursor + ROW.size + evd_len
        end = text + text_len
        kind = 'choice' if ordinal >> 31 else 'dialogue'
        suffix = f'choice/{(ordinal >> 16) & 0x7fff}/{ordinal & 0xffff}' if kind == 'choice' else f'dialogue/{ordinal}'
        key = f'Event/{event}.evd:{suffix}'
        expected.extend(f'{key}\t{package[text:end].hex()}\n'.encode())
        if event in seen:
            repeated.setdefault(kind, (cursor, end, key))
        seen.add(event)
        cursor = end
    assert cursor == len(package) - 32
    valid = run(exe, STORY)
    assert valid.returncode == 0, valid.stderr
    assert valid.stdout == expected

    at, end, key = repeated['dialogue']
    choice, _, choice_key = repeated['choice']
    mutant = tmp / 'mutant.at1ru'

    def reject(data, identity, reason):
        data[-32:] = hashlib.sha256(memoryview(data)[:-32]).digest()
        mutant.write_bytes(data)
        result = run(exe, mutant)
        assert (result.returncode, result.stdout, result.stderr.decode().strip()) == (2, b'', f'{identity}: {reason}')

    for delta in (24, 56):  # Hash of the embedded EVD, hash of this row's source span.
        data = bytearray(package)
        data[at + delta] ^= 1
        reject(data, key, 'source identity hash drift')

    data = bytearray(package)
    evd = at + ROW.size
    evd_len = ROW.unpack_from(data, at)[5]
    data[evd + 4] ^= 1  # First record's header word: structurally valid, outside the text span.
    # A repeated resource must match the authenticated bytes even when its claimed hash is unchanged.
    reject(data, key, 'same resource source drift')
    data[at + 24:at + 56] = hashlib.sha256(data[evd:evd + evd_len]).digest()
    reject(data, key, 'same resource source drift')

    for row, identity, reason in [(at, key, 'target span identity drift'),
                                  (choice, choice_key, 'choice target span identity drift')]:
        data = bytearray(package)
        data[row + 8] ^= 1  # Valid EVD, invalid per-target offset.
        reject(data, identity, reason)

    data = bytearray(package)
    data[end:end] = package[at:end]  # Exact duplicate, including valid span and both hashes.
    struct.pack_into('<I', data, HEADER.size - 4, HEADER.unpack_from(package)[-1] + 1)
    reject(data, key, 'duplicate target identity')


@pytest.mark.skipif(ELF is None or RPK is None or not (ELF.is_file() and RPK.is_file()),
                    reason='requires retail AT1_ELF/AT1_RPK or AT1_PRIVATE_ROOT')
def test_opening_event_source_admission(tmp_path):
    native = ROOT / 'native'
    exe = tmp_path / 'contracts'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1',
                    '-I', native, '-I', ROOT / 'upstream/runtime/runtime/include', '-I', runtime_core() / 'runtime/include',
                    ROOT / 'tests/native_text_overlay_test.cpp',
                    *(native / f'at1_{name}.cpp' for name in ('font_raster', 'ui_text', 'name_text', 'story_controls')),
                    '-o', exe], check=True, timeout=180)
    check_admission(exe, tmp_path)
