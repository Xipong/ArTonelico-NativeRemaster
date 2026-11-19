"""Complete scene producer closure through real ZIP verification; no game run."""
import hashlib
import json
import zipfile

import pytest
import test_package_port as ep

SCENE = 'tools/instrument_scene_units.py'
CONSUMER = 'tools/instrument_resource_units.py'


@pytest.fixture
def export_case(tmp_path, monkeypatch):
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    monkeypatch.setenv('AGENT_OUT_DIR', str(tmp_path))
    case = ep.ExportTests()
    case.setUp()
    try:
        yield case
    finally:
        case.doCleanups()


def test_full_source_binds_scene_without_player_receipts(export_case):
    case = export_case
    case.call(source=True)
    with zipfile.ZipFile(case.destination) as archive:
        manifest = json.loads(archive.read('package-manifest.json'))
        assert manifest['files'][SCENE]['sha256'] == hashlib.sha256(archive.read(SCENE)).hexdigest()
        assert manifest['provenance']['native_slice_tools'][SCENE] == manifest['files'][SCENE]
        assert 'native_pipeline' not in manifest['provenance']
    missing = case.rewrite_archive({SCENE: None})
    with pytest.raises(ValueError, match='required archive inventory missing'):
        ep.port.verify_archive(missing)


@pytest.mark.parametrize('source', [False, True])
def test_standalone_resource_source_cannot_omit_scene_helper(export_case, source):
    case = export_case
    ep.put(case.project, CONSUMER, 'def instrument_scene_registry(source): return source\n')
    (case.project / SCENE).unlink()
    response = case.call(source=source, success=False)
    assert 'missing regular input' in response['error']
    assert not case.destination.exists()


@pytest.mark.parametrize('removed', [SCENE, 'tools/instrument_battle_pointer_units.py', 'tools/at1_iso_root.py'])
def test_player_refuses_shortened_scene_producer_inventory(export_case, removed):
    case = export_case
    case.call()
    def shorten(manifest):
        manifest['provenance']['native_slice_tools'].pop(removed)
    changed = case.rewrite_archive({}, shorten)
    with pytest.raises(ValueError, match='native slice tool inventory missing'):
        ep.port.verify_archive(changed)


def test_player_refuses_trimmed_scene_hooks_after_rehashing_full_chain(export_case):
    case = export_case
    case.call()
    builder = ep.port.build_helper()
    receipts = ('at1-resource-instrumentation.json', 'at1-audio-instrumentation.json', builder.TEXTURE_LABEL_RECEIPT)
    changes, bindings = {}, {}
    with zipfile.ZipFile(case.destination) as archive:
        for filename in receipts:
            member = 'diagnostics/build/' + filename
            record = json.loads(archive.read(member))
            if filename == receipts[0]:
                # Remove the native scene owner while retaining the other hooks.
                assert record['hooks'].pop('0014EFE4')
            for previous, value in bindings.items():
                for files in (record['input']['files'], record['files']):
                    if previous in files:
                        files[previous] = value['sha256']
            data = (json.dumps(record, sort_keys=True) + '\n').encode()
            changes[member] = data
            bindings[filename] = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
    def rebind(manifest):
        p = manifest['provenance']
        for mode, filename in (('resource', receipts[0]), ('audio', receipts[1]), ('texture_label', receipts[2])):
            p['native_pipeline'][mode]['receipt'] = bindings[filename]
            target = p['texture_label_hooks'] if mode == 'texture_label' else p['native_slices'][mode]
            target['receipt'] = bindings[filename]
    changed = case.rewrite_archive(changes, rebind)
    with pytest.raises(ValueError, match='native slice archive transform receipt mismatch: resource'):
        ep.port.verify_archive(changed)
