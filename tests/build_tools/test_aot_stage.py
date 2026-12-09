"""Every AOT producer publishes a complete new directory or rolls it back."""
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from aot_stage import publish


def test_receipt_collision_rolls_back_only_the_claimed_directory(tmp_path):
    output = tmp_path / 'stage'
    files = {'unit_0000.cpp': b'source', 'receipt.json': b'predecessor'}
    with pytest.raises(FileExistsError):
        publish(output, files, 'receipt.json', {})
    assert not output.exists()

    output.mkdir()
    witness = output / 'receipt.json'
    witness.write_bytes(b'other writer')
    with pytest.raises(FileExistsError):
        publish(output, files, 'receipt.json', {})
    assert witness.read_bytes() == b'other writer'
    assert not (output / 'unit_0000.cpp').exists()
