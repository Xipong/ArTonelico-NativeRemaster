"""Check retail movie dimensions against the selector and installed MPEG streams."""
import hashlib
import os
from pathlib import Path, PurePosixPath
import struct
import sys

import pytest

from retail_test_inputs import private_path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from aot_stage import ELF_SHA256
from game_source_bindings import ElfImage


def test_retail_movie_dimensions():
    source = private_path('retail-files/SLPS_256.04', 'AT1_ELF', 'AT1_RETAIL_ELF')
    if source is None:
        pytest.skip('set AT1_ELF to the pinned retail executable')
    raw = source.read_bytes()
    assert hashlib.sha256(raw).hexdigest() == ELF_SHA256
    image = ElfImage(raw)
    threshold, = struct.unpack('<f', image.read(0x9910CC, 4))
    directory = os.getenv('AT1_MOVIE_STRIP_ASSETS')
    selected = {35, 41, 42, 72, *range(85, 99), 100, 101}
    sizes = {}
    for ordinal in range(104):
        address, _, sx, sy, _ = struct.unpack('<IIffI', image.read(0x5922A0 + 20 * ordinal, 20))
        path = PurePosixPath(image.cstring(address, 64)[:-1].decode('ascii').upper())
        assert path.parts[0] == 'MOVIE' and '..' not in path.parts and path.suffix == '.SFD'
        size = (320, 224) if min(sx, sy) >= threshold else (640, 448)
        sizes[str(path)] = size
        if directory:
            with Path(directory).joinpath(*path.parts[1:]).open('rb') as stream:
                window = stream.read(65536)
            offset = window.find(b'\x00\x00\x01\xb3')
            assert 0 <= offset <= len(window) - 12, path
            dimensions = int.from_bytes(window[offset + 4:offset + 7], 'big')
            if ordinal in selected:
                assert (dimensions >> 12, dimensions & 4095) == size, path
    assert len(sizes) == 102
    assert sizes['MOVIE/AT_OP01.SFD'] == (640, 448)
    for index in range(1, 8):
        assert sizes[f'MOVIE/OP/OP_ROLL{index}.SFD'] == (320, 224)
