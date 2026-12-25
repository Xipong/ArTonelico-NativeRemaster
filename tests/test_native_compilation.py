"""One admitted input and one published product replace intermediate producers."""
from copy import deepcopy
import importlib
import json
from pathlib import Path
import shutil
import sys

import pytest

from retail_render_probe import ROOT, retail_inputs
from native_compilation_fixture import compile_sources

sys.path.insert(0, str(ROOT / 'tools'))
build = importlib.import_module('build_windows')
stage = importlib.import_module('aot_stage')
workspace = importlib.import_module('build_workspace')


@pytest.fixture(scope='module')
def compilation(tmp_path_factory):
    raw, elf = retail_inputs()
    root = tmp_path_factory.mktemp('native-compilation')
    cache = workspace.TransformCache(root / 'cache', ROOT, ROOT / 'upstream/runtime', elf)
    compiled = compile_sources(raw, elf, cache=cache)
    output = root / 'generated'
    compiled.write(output)
    native = {'elf_sha256': stage.ELF_SHA256, 'native_compilation': {
        'path': str(output / stage.COMPILATION_RECEIPT),
        **build.file_binding(output / stage.COMPILATION_RECEIPT)}}
    return raw, elf, root, compiled, native


def test_single_product_is_complete_and_original_is_immutable(compilation):
    raw, _, root, compiled, native = compilation
    record = build.read_native_compilation(root / 'generated', native)
    assert tuple(record['stages']) == stage.NATIVE_STAGES
    assert set(p.name for p in (root / 'generated').iterdir()) == set(compiled.files) | {stage.COMPILATION_RECEIPT}
    assert not any(name.endswith('-instrumentation.json') or name.endswith('-hooks-binding.json')
                   for name in compiled.files)
    assert compiled.original['unit_0005.cpp'] == (raw / 'unit_0005.cpp').read_bytes()
    assert compiled.files['unit_0005.cpp'] != compiled.original['unit_0005.cpp']
    with pytest.raises(TypeError):
        compiled.original['unit_0005.cpp'] = b'changed'
    with pytest.raises(TypeError):
        compiled.files['unit_0005.cpp'] = b'changed'


def test_cached_compilation_has_identical_complete_result(compilation):
    raw, elf, root, compiled, _ = compilation
    cache = workspace.TransformCache(root / 'cache', ROOT, ROOT / 'upstream/runtime', elf)
    reused = compile_sources(raw, elf, cache=cache)
    from native_plan import GENERATED_STAGES
    assert cache.hits == ['native', *(mode for mode in stage.NATIVE_STAGES if mode not in GENERATED_STAGES)]
    assert reused.record == compiled.record
    assert reused.files == compiled.files


def test_raw_inventory_and_final_product_mutations_are_refused(compilation, tmp_path):
    raw, elf, root, compiled, native = compilation
    changed = tmp_path / 'raw'
    shutil.copytree(raw, changed)
    unit = changed / 'unit_0005.cpp'
    unit.write_bytes(unit.read_bytes() + b'// mutation outside native hook bodies\n')
    with pytest.raises(ValueError, match='raw translation producer/inventory'):
        compile_sources(changed, elf)
    output = tmp_path / 'generated'
    compiled.write(output)
    bound = {'elf_sha256': native['elf_sha256'], 'native_compilation': {
        'path': str(output / stage.COMPILATION_RECEIPT),
        **build.file_binding(output / stage.COMPILATION_RECEIPT)}}
    unit = output / 'unit_0005.cpp'
    unit.write_bytes(unit.read_bytes() + b'// changed after generation\n')
    with pytest.raises(ValueError, match='final generated inventory'):
        build.read_native_compilation(output, bound)


@pytest.mark.parametrize('before,after', (
    (b'case 299u: goto L_00102298;', b'case 299u: goto L_0010229C;'),
    (b'    c.budget -= 7;', b'    c.budget -= 8;'),
))
def test_rehashed_raw_is_checked_against_the_actual_producer(compilation, tmp_path, before, after):
    raw, elf, root, compiled, _ = compilation
    changed = tmp_path / 'raw'
    shutil.copytree(raw, changed)
    unit = changed / 'unit_0000.cpp'
    body = unit.read_bytes()
    assert before in body
    unit.write_bytes(body.replace(before, after, 1))
    proof = changed / stage.RAW_RECEIPT
    record = json.loads(proof.read_bytes())
    record['files'][unit.name] = stage.sha(unit.read_bytes())
    proof.write_text(json.dumps(record))
    # Even a populated cache cannot certify different bytes with reissued hashes.
    cache = workspace.TransformCache(root / 'cache', ROOT, ROOT / 'upstream/runtime', elf)
    with pytest.raises(ValueError, match='raw translation source authenticity'):
        compile_sources(changed, elf, through='text', cache=cache)
    assert not cache.hits


@pytest.mark.parametrize('mutation', ('missing-stage', 'reordered-stage', 'raw-inventory', 'producer', 'consumer', 'asset'))
def test_portable_compilation_receipt_rejects_provenance_drift(compilation, mutation):
    _, _, _, compiled, _ = compilation
    record = deepcopy(compiled.record)
    if mutation == 'missing-stage':
        del record['stages']['fmv']
    elif mutation == 'reordered-stage':
        value = record['stages'].pop('text')
        record['stages']['text'] = value
    elif mutation == 'raw-inventory':
        record['raw']['files']['unit_0005.cpp'] = '0' * 64
    elif mutation == 'producer':
        record['stages']['fastboot']['instrumenter_sha256'] = '0' * 64
    elif mutation == 'asset':
        record['stages']['ui_text']['assets']['at1_ui_bindings.hpp'] = '0' * 64
    else:
        record['stages']['controller']['module_sources']['native/at1_native_controller.cpp'] = '0' * 64
    with pytest.raises(ValueError):
        stage.validate_compilation_record(record, source_hashes=compiled.sources)


def test_diagnostic_stage_is_prefix_of_the_same_compiler(compilation):
    raw, elf, _, _, _ = compilation
    prefix = compile_sources(raw, elf, through='text')
    assert tuple(prefix.stages) == ('fastboot', 'text')
    with pytest.raises(ValueError, match='incomplete native compilation'):
        stage.validate_compilation_record(prefix.record)
    stage.validate_compilation_record(prefix.record, complete=False)

def test_raw_receipt_admission_uses_captured_bytes(tmp_path, monkeypatch):
    from native_compilation import read_translation

    elf = ROOT / 'game-data/boot.elf'
    if not elf.is_file():
        pytest.skip('requires the retail ELF')
    files = {'units.hpp': b'// header', 'unit_0000.cpp': b'// body'}
    for name, data in files.items():
        (tmp_path / name).write_bytes(data)
    proof = tmp_path / stage.RAW_RECEIPT
    proof.write_bytes(b'{broken receipt')
    valid = json.dumps({'format': 'at1-raw-ee-translation-v1',
                        'files': stage.file_hashes(files),
                        'inputs': {'elf': stage.ELF_SHA256, 'translator': '0' * 64}})
    read_inputs = stage.read_inputs

    def replace_after_capture(folder):
        captured = read_inputs(folder)
        proof.write_text(valid, encoding='utf-8')
        return captured

    monkeypatch.setattr(stage, 'read_inputs', replace_after_capture)
    with pytest.raises(ValueError):
        read_translation(tmp_path, elf)
