"""Subtitle results and zero video reads from the mounted catalog; synthetic assets only."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys

import pytest

from test_component_disc_reader import SECTOR, layout_bytes, named_package
from test_native_file_io import RUNTIME, compile_fixture

pytestmark = pytest.mark.skipif(sys.platform != 'linux', reason='Linux pread link wrapper')


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    return compile_fixture(tmp_path_factory, 'fmv-subtitle-source', 'fmv_subtitle_source_cpu.cpp',
                           [RUNTIME.parent / 'core/runtime/src/os.cpp', RUNTIME / 'src/render/queue.cpp'],
                           ['-I' + str(RUNTIME.parent / 'host'), '-Wl,--wrap=pread'])


def observe(executable, *args):
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    result = subprocess.run([executable, *args], capture_output=True, text=True, env=env, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    print(result.stderr, end='')
    print(result.stdout, end='')


def test_subtitle_admission_does_not_read_video_at_boot_or_frame(executable, tmp_path):
    good = {
        'movies/AT_OP01.SFD': bytes(range(256)) * 4097 + b'\x93',
        'movies/OP/AVAN_AT.SFD': b'a different stream' * 66501 + b'\x35',
        'movies/AT_OP02.SFD': b'wrong geometry',
        'movies/ED/ENDING20.SFD': b'not requested',
    }

    def installed(root, corrupt):
        root.mkdir()
        layout, rows = named_package(root)
        offset = 23 * SECTOR
        for i, (name, expected) in enumerate(good.items(), 3):
            part = root / name
            part.parent.mkdir(parents=True, exist_ok=True)
            actual = expected[:-1] + b'\x00' if corrupt and name == 'movies/OP/AVAN_AT.SFD' else expected
            part.write_bytes(actual)
            rows.append([offset, len(actual), hashlib.sha256(actual).hexdigest(), name])
            offset += len(expected)
            padding = bytes(-offset % SECTOR)
            if padding:
                gap = f'_disc/gap-{i}.bin'
                (root / gap).write_bytes(padding)
                rows.append([offset, len(padding), hashlib.sha256(padding).hexdigest(), gap])
                offset += len(padding)
        layout.write_bytes(layout_bytes(offset, rows))
        return layout

    one, two = (installed(tmp_path / label, corrupt) for label, corrupt in [('one', False), ('two', True)])
    assert one.read_bytes() != two.read_bytes()
    elf = bytes.fromhex('2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
    rows = [
        (35, 24000, 640, 448, good['movies/AT_OP01.SFD']),
        (41, 24000, 320, 224, good['movies/AT_OP02.SFD']),
        (93, 30000, 640, 448, good['movies/OP/AVAN_AT.SFD']),
        (97, 30000, 640, 448, b'missing component'),
    ]
    data = b'AT1FMV09' + elf + struct.pack('<I', len(rows))
    for record, rate, width, height, sfd in rows:
        data += struct.pack('<6I', record, rate, 5, len(sfd), width, height)
        data += hashlib.sha256(sfd).digest() + struct.pack('<7I', 1, 0, 1, 0, 0, 1, 1) + b'\x00\xff\xff'
    pack = tmp_path / 'subtitle-pack.bin'
    pack.write_bytes(data)
    invalid = tmp_path / 'trailing-subtitle-pack.bin'
    invalid.write_bytes(data + b'\x00')
    observe(executable, 'fixture', one, pack, two, invalid)


def test_complete_retail_subtitle_pack(executable):
    configured = [os.environ.get(key, '') for key in ('AT1_FMV_ADMISSION_LAYOUT', 'AT1_FMV_ADMISSION_PACK',
                                                      'AT1_FMV_ADMISSION_RECORDS')]
    if not all(configured):
        pytest.skip('set the installed layout, actual RU pack and its independent expected admission roster')
    layout, pack, records = configured
    assert Path(layout).is_file() and Path(pack).is_file()
    observe(executable, 'retail', layout, pack, *records.split())
