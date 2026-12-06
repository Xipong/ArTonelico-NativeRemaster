"""Actual ioman read audio/file seam; CPU fixtures are not live audio parity."""
import importlib.util
from pathlib import Path

import pytest

P = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('audio_file_fixtures', P / 'tests/test_native_file_io.py')
assert spec is not None and spec.loader is not None
shared = importlib.util.module_from_spec(spec)
spec.loader.exec_module(shared)
R = shared.RUNTIME


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    return shared.compile_fixture(tmp_path_factory, 'native-audio-file', 'native_audio_file_cpu.cpp',
                                  [R / 'src/iop/io.cpp', R / 'src/iop/libs.cpp'])


@pytest.fixture
def payload(tmp_path):
    root = tmp_path / 'audio file seam данные'
    root.mkdir()
    # Larger than the unchanged 2 MiB IOP allocation limit, unaligned to the
    # component seam and with a zeroed interior region. No original asset bytes.
    length, start = (2 << 20) + 37, 31 * shared.game_data.SECTOR
    data = bytearray(34 * (64 << 10))
    data[start:start + length] = bytes((i * 13 + i // 257) & 255 for i in range(length))
    data[3 * (64 << 10):4 * (64 << 10)] = bytes((64 << 10))
    image, expected = root / 'source.iso', root / 'expected.bin'
    image.write_bytes(data)
    expected.write_bytes(data[start:start + length])
    component = shared.write_layout(root, data, start + length)
    return image, component, expected


def test_registered_audio_file_read_publication_and_state(executable, payload):
    mode = 'native'
    image, component, expected = payload
    result = shared.run(executable, 'audio-file-' + mode, component, expected)
    assert result['transfers'] == 34


def test_registered_audio_file_failed_staging_is_not_published(executable, payload):
    _, component, expected = payload
    shared.run(executable, 'audio-file-truncated', component, expected)
