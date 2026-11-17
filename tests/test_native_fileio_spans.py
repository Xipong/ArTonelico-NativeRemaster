"""Both production FILEIO RPC packet layouts use verified native transfers."""
import json
import os
import struct
import subprocess

import pytest
import test_native_file_io as base

payload = base.payload


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    return base.compile_fixture(tmp_path_factory, 'native-fileio-spans', 'native_fileio_spans_cpu.cpp',
                                [base.RUNTIME / 'src/iop/io.cpp'])


@pytest.mark.parametrize('layout', ['old', 'async', 'old-under-async'])
@pytest.mark.parametrize('mode', ['native', 'legacy', 'crc', 'truncated', 'clipped',
                                  'eof', 'empty', 'badfd', 'alias', 'memory'])
def test_fileio_native_publication_and_reply_contract(executable, payload, layout, mode):
    image, pack, _ = payload
    if mode == 'crc':
        raw = bytearray(pack.read_bytes())
        offset, size, _ = struct.unpack_from('<QII', raw, 128 + 4 * 16)
        assert size == base.game_data.BLOCK
        raw[offset + size - 1] ^= 1
        pack.write_bytes(raw)
    environment = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    result = subprocess.run([str(executable), layout, mode,
                             str(image if mode == 'legacy' else pack), str(image)],
                            env=environment, capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    report = json.loads(result.stdout)
    assert report['case'] == layout + '-' + mode and report['checks'] >= 10
    if mode == 'native':
        assert report['largest_allocation'] < 163840
    print(result.stdout.strip())
