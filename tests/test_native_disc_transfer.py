"""Actual native PAK-to-guest consumers, including failed multi-block reads."""
import json
import os
import struct
import subprocess

import pytest

import test_native_file_io as base

payload = base.payload


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    return base.compile_fixture(tmp_path_factory, 'native-disc-transfer', 'native_disc_transfer_cpu.cpp',
                                [base.RUNTIME / 'src/iop' / name for name in
                                 ('io.cpp', 'cdvd.cpp', 'cdvdfsv.cpp')])


def run(executable, payload, consumer, mode):
    image, pack, _ = payload
    if mode == 'crc':
        raw = bytearray(pack.read_bytes())
        offset, size, _ = struct.unpack_from('<QII', raw, 128 + 4 * 16)
        assert size == base.game_data.BLOCK
        raw[offset + size - 1] ^= 1
        pack.write_bytes(raw)
    environment = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    result = subprocess.run([str(executable), consumer, mode,
                             str(image if mode == 'legacy' else pack), str(image)],
                            env=environment, capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report['case'] == consumer + '-' + mode and report['checks'] >= 10
    print(result.stdout.strip())
    return report


@pytest.mark.parametrize('consumer', ['ioman', 'cdvd', 'stream', 'fsv', 'ee'])
@pytest.mark.parametrize('mode', ['native', 'legacy', 'crc', 'truncated'])
def test_production_consumer_transfers(executable, payload, consumer, mode):
    report = run(executable, payload, consumer, mode)
    assert report['requested_bytes'] == 327680
    if mode == 'native':
        assert report['largest_allocation'] < report['requested_bytes'] // 2
    if mode == 'legacy':
        assert report['largest_allocation'] >= report['requested_bytes']


@pytest.mark.parametrize('consumer', ['ioman', 'cdvd', 'stream', 'fsv'])
def test_watched_iop_spans_keep_byte_dispatch(executable, payload, consumer):
    run(executable, payload, consumer, 'watched')


def test_ee_last_partial_sector_still_validates_full_source(executable, payload):
    run(executable, payload, 'ee', 'clipped')
