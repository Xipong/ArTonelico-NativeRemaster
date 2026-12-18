"""Retail FILEIO RPC uses verified native transfers."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import json

import pytest
from native_fixture_build import run_native
import test_native_file_io as base

payload = base.payload


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    return base.compile_fixture(tmp_path_factory, 'native-fileio-spans', 'native_fileio_spans_cpu.cpp',
                                [base.RUNTIME / 'src/iop/io.cpp'])


@pytest.mark.parametrize('mode', ['native', 'truncated', 'clipped',
                                  'eof', 'empty', 'badfd', 'alias', 'memory'])
def test_fileio_native_publication_and_reply_contract(executable, payload, mode):
    image, component, _ = payload
    result = run_native(executable, mode, component, image, timeout=60, drop_prefixes=('PS2_',))
    report = json.loads(result.stdout)
    assert report['case'] == mode and report['checks'] >= 10
