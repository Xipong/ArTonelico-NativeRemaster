"""Every AOT producer publishes a complete new directory or rolls it back."""
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from aot_stage import AotProducer, publish


def test_write_failure_rolls_back_only_the_claimed_directory(tmp_path, monkeypatch):
    output = tmp_path / 'stage'
    files = {'unit_0000.cpp': b'source', 'receipt.json': b'receipt'}
    opened = Path.open
    def fail_receipt(path, *args, **kwargs):
        if path.name == 'receipt.json' and args == ('xb',):
            raise OSError('controlled write failure')
        return opened(path, *args, **kwargs)
    monkeypatch.setattr(Path, 'open', fail_receipt)
    with pytest.raises(OSError, match='controlled write failure'):
        publish(output, files)
    assert not output.exists()

    output.mkdir()
    witness = output / 'receipt.json'
    witness.write_bytes(b'other writer')
    with pytest.raises(FileExistsError):
        publish(output, files)
    assert witness.read_bytes() == b'other writer'
    assert not (output / 'unit_0000.cpp').exists()


@pytest.mark.parametrize('change', ['edited', 'added', 'removed'])
def test_predecessor_cannot_change_between_transform_and_publish(tmp_path, change):
    source, output = tmp_path / 'source', tmp_path / 'output'
    source.mkdir()
    (source / 'units.hpp').write_bytes(b'header')
    unit = source / 'unit_0000.cpp'
    unit.write_bytes(b'original')
    def transform(stage, elf):
        result = stage.inputs | {unit.name: b'transformed'}
        if change == 'edited':
            unit.write_bytes(b'replaced')
        elif change == 'added':
            (source / 'unit_0001.cpp').write_bytes(b'new')
        else:
            unit.unlink()
        return stage.publish(result, {})
    producer = AotProducer('receipt.json', transform)
    with pytest.raises(ValueError, match='changed during translation'):
        producer(source, output, None)
    assert not output.exists()
