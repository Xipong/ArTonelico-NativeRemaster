"""The real retail initializer, independent of the native rendering implementation."""
import os
from pathlib import Path
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import inspect_title_strip_sources as title


def test_retail_title_strip_descriptors():
    path = os.environ.get('AT1_ELF') or os.environ.get('AT1_RETAIL_ELF')
    if not path:
        pytest.skip('set AT1_ELF to the pinned retail executable for the title source witness')
    data = Path(path).read_bytes()
    report = title.inspect(data)
    assert len(report['strips']) == 14
    assert report['strips'][-1]['logical_rect'] == [0, 416, 640, 32]
    # Runtime integer camera shifts translate geometry without changing the tile UV range.
    shifted, count = title.descriptors(title.Source(data), (-9, 17))
    assert count == report['descriptor_instructions_executed']
    for i, row in enumerate(shifted):
        assert row['logical_rect'] == [-9, 17 + 32 * i, 640, 32]
        assert row['uv0_12_4'] == [8, 8]
        assert row['uv1_12_4'] == [10248, 520]
    corrupted = bytearray(data)
    corrupted[title.BEGIN - 0xFF000] ^= 1
    with pytest.raises(ValueError, match='exact SLPS-25604 retail ELF'):
        title.inspect(corrupted)
