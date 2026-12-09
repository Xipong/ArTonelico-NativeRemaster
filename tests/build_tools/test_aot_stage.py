"""Every AOT producer publishes a complete new directory or rolls it back."""
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from aot_stage import AotStage, publish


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


@pytest.mark.parametrize('change', ['edited', 'added', 'removed'])
def test_predecessor_cannot_change_between_transform_and_publish(tmp_path, change):
    source, output = tmp_path / 'source', tmp_path / 'output'
    source.mkdir()
    (source / 'units.hpp').write_bytes(b'header')
    unit = source / 'unit_0000.cpp'
    unit.write_bytes(b'original')
    stage = AotStage(source, output, 'receipt.json')
    result = stage.inputs | {unit.name: b'transformed'}
    if change == 'edited':
        unit.write_bytes(b'replaced')
    elif change == 'added':
        (source / 'unit_0001.cpp').write_bytes(b'new')
    else:
        unit.unlink()
    with pytest.raises(ValueError, match='changed during translation'):
        stage.publish(result, {})
    assert not output.exists()
