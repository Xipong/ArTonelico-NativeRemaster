"""The native compiler admits one stable source inventory and publishes atomically."""
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from aot_stage import publish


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
def test_raw_cannot_change_between_admission_and_publication(tmp_path, monkeypatch, change):
    from contextlib import nullcontext
    import native_plan
    import aot_stage
    import native_compilation

    source, output = tmp_path / 'source', tmp_path / 'output'
    source.mkdir()
    (source / 'units.hpp').write_bytes(b'header')
    unit = source / 'unit_0000.cpp'
    unit.write_bytes(b'original')
    (source / 'unit_0002.cpp').write_bytes(b'unaffected')
    elf = tmp_path / 'boot.elf'
    elf.write_bytes(b'explicit compiler-boundary fixture')
    aot_stage.write_raw_translation_receipt(source, {'elf': aot_stage.sha(elf.read_bytes())})

    def generate(modes, original, *args, **kwargs):
        assert modes == ('fastboot', 'text')
        result = {**original, unit.name: b'transformed'}
        if change == 'edited':
            unit.write_bytes(b'replaced')
        elif change == 'added':
            (source / 'unit_0001.cpp').write_bytes(b'new')
        else:
            unit.unlink()
        return result, {mode: {} for mode in modes}

    monkeypatch.setattr(native_compilation, 'native_tool_imports', lambda _: nullcontext())
    monkeypatch.setattr(native_plan, 'generate_native', generate)
    monkeypatch.setattr(aot_stage, 'require_retail_elf', lambda data: data)
    with pytest.raises(ValueError, match='changed during translation'):
        native_compilation.compile_native_sources(source, elf, tmp_path, through='text').write(output)
    assert not output.exists()


def test_inline_implementation_is_a_compilation_input(tmp_path, monkeypatch):
    import aot_stage

    monkeypatch.setattr(aot_stage, 'aot_tool_inventory', lambda project: {})
    implementation = tmp_path / 'upstream/runtime/runtime/include/ps2/ram_publication.inl'
    implementation.parent.mkdir(parents=True)
    implementation.write_bytes(b'original')
    before = aot_stage.source_inventory(tmp_path)
    implementation.write_bytes(b'edited')
    assert before != aot_stage.source_inventory(tmp_path)


@pytest.mark.parametrize('replace', ['directory', 'file'])
def test_source_inventory_rechecks_paths_with_identical_bytes(tmp_path, monkeypatch, replace):
    import aot_stage

    monkeypatch.setattr(aot_stage, 'aot_tool_inventory', lambda project: {})
    folder = tmp_path / 'native'
    folder.mkdir()
    header = folder / 'header.hpp'
    header.write_bytes(b'original')
    (folder / 'another.hpp').write_bytes(b'other')
    assert set(aot_stage.source_inventory(tmp_path)) == {'native/another.hpp', 'native/header.hpp'}
    member = folder if replace == 'directory' else header
    target = tmp_path / 'elsewhere'
    member.rename(target)
    try:
        member.symlink_to(target, target_is_directory=replace == 'directory')
    except OSError:
        pytest.skip('symlinks are unavailable')
    with pytest.raises(ValueError, match='symlink'):
        aot_stage.source_inventory(tmp_path)
