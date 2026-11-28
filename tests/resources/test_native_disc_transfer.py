"""Actual component-to-guest consumers, including failed multi-extent reads."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import json
import os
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
    image, component, _ = payload
    environment = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    result = subprocess.run([str(executable), consumer, mode,
                             str(component), str(image)],
                            env=environment, capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report['case'] == consumer + '-' + mode and report['checks'] >= 10
    print(result.stdout.strip())
    return report


@pytest.mark.parametrize('consumer', ['ioman', 'cdvd', 'stream', 'fsv', 'ee'])
@pytest.mark.parametrize('mode', ['native', 'truncated'])
def test_production_consumer_transfers(executable, payload, consumer, mode):
    report = run(executable, payload, consumer, mode)
    assert report['requested_bytes'] == 327680
    if mode == 'native':
        assert report['largest_allocation'] == report['requested_bytes']


@pytest.mark.parametrize('consumer', ['ioman', 'cdvd', 'stream', 'fsv'])
def test_watched_iop_spans_keep_byte_dispatch(executable, payload, consumer):
    run(executable, payload, consumer, 'watched')


@pytest.mark.parametrize('mode', ['clipped', 'clipped-truncated'])
def test_ee_last_partial_sector_still_validates_full_source(executable, payload, mode):
    run(executable, payload, 'ee', mode)


@pytest.mark.parametrize('consumer', ['cdvd', 'stream', 'fsv', 'ee'])
def test_sector_transfer_needs_a_live_mount(executable, payload, consumer):
    run(executable, payload, consumer, 'unmounted')
