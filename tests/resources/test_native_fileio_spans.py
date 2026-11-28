"""Both production FILEIO RPC packet layouts use verified native transfers."""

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
    return base.compile_fixture(tmp_path_factory, 'native-fileio-spans', 'native_fileio_spans_cpu.cpp',
                                [base.RUNTIME / 'src/iop/io.cpp'])


@pytest.mark.parametrize('layout', ['old', 'async', 'old-under-async'])
@pytest.mark.parametrize('mode', ['native', 'truncated', 'clipped',
                                  'eof', 'empty', 'badfd', 'alias', 'memory'])
def test_fileio_native_publication_and_reply_contract(executable, payload, layout, mode):
    image, component, _ = payload
    environment = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    result = subprocess.run([str(executable), layout, mode,
                             str(component), str(image)],
                            env=environment, capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report['case'] == layout + '-' + mode and report['checks'] >= 10
    if mode == 'native':
        assert report['largest_allocation'] == 327680
    print(result.stdout.strip())
