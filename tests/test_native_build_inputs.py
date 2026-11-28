"""Build/export input gates using scoped Git trees and invented SOURCE payloads.

The archive fixture does not compile or launch a game. Real retail AOT receipts
are checked separately in the local review; no private game inputs enter tests.
"""
from __future__ import annotations

import copy
import hashlib
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

import pytest

import test_package_port as ep

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import source_tree_binding

SPEC = importlib.util.spec_from_file_location('_native_build_inputs_builder', ROOT / 'tools/build_windows.py')
build = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(build)
port = ep.port


def git(root, *args):
    return subprocess.check_output(['git', '-C', str(root), *args], stderr=subprocess.PIPE)


def snapshots(test):
    for label in ('runtime',):
        source = getattr(test, label)
        path = test.root / (label + '-source-tree.json')
        path.write_text(json.dumps(source_tree_binding.capture(source), sort_keys=True, indent=2) + '\n')
        setattr(test, label + '_binding', path)


def args(test):
    return port.parser().parse_args([
        '--source-only', '--project', str(test.project),
        '--runtime-source', str(test.runtime),
        '--runtime-binding', str(test.runtime_binding),
        '--destination', str(test.destination),
    ])


def rewrite_archive(test, changes=None, change_manifest=None):
    """Update the ZIP and ordinary file hashes; exercise provenance, not CRCs."""
    with zipfile.ZipFile(test.destination) as original:
        files = {name: original.read(name) for name in original.namelist()}
    manifest = json.loads(files.pop('package-manifest.json'))
    for name, data in (changes or {}).items():
        if data is None:
            files.pop(name)
            manifest['files'].pop(name)
        else:
            files[name] = data
            manifest['files'][name] = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
    if change_manifest:
        change_manifest(manifest)
    rewritten = test.root / 'rewritten-source.zip'
    with zipfile.ZipFile(rewritten, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
        for name, data in files.items():
            archive.writestr(name, data)
        archive.writestr('package-manifest.json', json.dumps(manifest))
    return rewritten


@pytest.fixture
def source_export(tmp_path, monkeypatch):
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    monkeypatch.setenv('AGENT_OUT_DIR', str(tmp_path))
    test = ep.ExportTests()
    test.setUp()
    try:
        # Preserve the complete current fixture; commit the scoped runtime
        # in the parent project, as the public checkout is structured.
        for label in ('runtime',):
            old = getattr(test, label)
            shutil.rmtree(old / '.git')
            target = test.project / 'upstream' / label
            target.parent.mkdir(parents=True, exist_ok=True)
            # The complete fixture may already place repo-relative canonical
            # runtime sources in the new subtree. Join both inventories without
            # replacing a different byte at an overlapping path.
            for source in old.rglob('*'):
                staged = target / source.relative_to(old)
                if source.is_file() and staged.exists():
                    assert source.read_bytes() == staged.read_bytes(), staged
            shutil.copytree(old, target, dirs_exist_ok=True)
            shutil.rmtree(old)
            setattr(test, label, target)
        for name in ('tools/instrument_ui_text_units.py', 'tools/game_source_bindings.py',
                     'tools/source_tree_binding.py', 'tools/input_source_profiles.py',
                     'config/game-bindings/slps-25604-ui.json'):
            ep.put(test.project, name, (ROOT / name).read_bytes())
        for name in (*port.SLICE_NATIVE_FILES, *port.SYSTEM_NATIVE_FILES, *port.TEXTURE_LABEL_NATIVE_FILES):
            data = (ROOT / 'native' / name).read_bytes()
            ep.put(test.project, 'native/' + name, data)
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                ep.put(test.runtime, staged, data)
        slice_tools = port.SLICE_TOOLS
        for name in (*slice_tools, *build.texture_label_source_files(ROOT)):
            ep.put(test.project, name, (ROOT / name).read_bytes())
        for name in port.ADX_SOURCES:
            ep.put(test.runtime, name, (ROOT / 'upstream/runtime' / name).read_bytes())
        ep.put(test.runtime, 'host/music_capture_file.hpp', (ROOT/'upstream/runtime/host/music_capture_file.hpp').read_bytes())
        ep.put(test.runtime, 'host/main.cpp', '// invented source inventory fixture\n')
        ep.put(test.runtime, 'runtime/src/system.cpp', '// invented source inventory fixture\n')
        ep.put(test.runtime, 'runtime/src/inventory_probe.cpp', '// ordinary committed source\n')
        ep.put(test.runtime, 'runtime/include/inventory_probe.hpp', '#pragma once\n')
        git(test.project, 'init', '-q')
        git(test.project, 'config', 'user.name', 'Build input test')
        git(test.project, 'config', 'user.email', 'build-inputs@example.invalid')
        git(test.project, 'config', 'commit.gpgsign', 'false')
        git(test.project, 'config', 'core.autocrlf', 'false')
        git(test.project, 'add', '.')
        git(test.project, 'commit', '-qm', 'committed vendored sources')
        snapshots(test)
        yield test
    finally:
        test.doCleanups()


def test_historical_game_headers_resolve_committed_subtree(source_export, tmp_path):
    test = source_export
    generated = tmp_path / 'generated'
    generated.mkdir()
    (generated / 'unit.cpp').write_text('#include "inventory_probe.hpp"\n')
    identity = build.source_identity(test.runtime, test.runtime_binding)
    expected = build.game_inputs(generated, test.runtime)
    assert build.game_inputs(generated, test.runtime, identity) == expected
    header = test.runtime / 'runtime/include/inventory_probe.hpp'
    header.write_text('// current worktree must not replace historical bytes\n')
    assert build.game_inputs(generated, test.runtime, identity) == expected
    assert build.game_inputs(generated, test.runtime) != expected
    for prefix in ('../runtime', '/runtime', 'upstream//runtime', 'upstream/../runtime'):
        with pytest.raises(ValueError, match='root prefix'):
            build.game_inputs(generated, test.runtime, {**identity, 'root_prefix': prefix})


def test_builder_exporter_share_clean_scoped_identity_and_ignore_parent_dirt(source_export):
    test = source_export
    explicit = build.source_identity(test.runtime, test.runtime_binding)
    assert build.source_identity(test.runtime, None) == explicit
    assert port.source_identity(test.runtime, test.runtime_binding, test.project) == explicit
    assert explicit['modified_files'] == {}
    assert explicit['root_prefix'] == 'upstream/runtime'
    assert 'runtime/include/at1_resource_manifest.hpp' not in explicit['source_files']
    assert 'runtime/include/at1_resource_identity.hpp' not in explicit['source_files']
    assert 'runtime/include/inventory_probe.hpp' in explicit['source_files']
    assert 'runtime/include/at1_native_ui.hpp' not in explicit['source_files']
    assert 'runtime/include/at1_text_renderer.hpp' not in explicit['source_files']
    assert 'runtime/include/at1_ui_canvas.hpp' not in explicit['source_files']
    assert 'runtime/include/at1_texture_labels.hpp' not in explicit['source_files']
    assert 'runtime/src/at1_texture_labels.cpp' not in explicit['source_files']
    assert 'runtime/src/gs/gpu/at1_native_ui_bridge.hpp' not in explicit['source_files']
    ep.put(test.project, 'README.md', 'unrelated tracked parent change\n')
    ep.put(test.project, 'untracked-parent.md', 'unrelated untracked parent change\n')
    git(test.project, 'add', 'README.md')
    assert build.source_identity(test.runtime, None) == explicit
    assert port.source_identity(test.runtime, test.runtime_binding, test.project) == explicit
    assert port.verified_source_files(explicit) == explicit['source_files']


def test_builder_exporter_require_explicit_snapshot_for_actual_changes(source_export):
    test = source_export
    ep.put(test.runtime, 'runtime/src/inventory_probe.cpp', '// reviewed changed source\n')
    ep.put(test.runtime, 'runtime/include/added.hpp', '#pragma once\n')
    with pytest.raises(ValueError, match='explicit reviewed'):
        build.source_identity(test.runtime, None)
    with pytest.raises(ValueError, match='inventory drift|content drift'):
        port.source_identity(test.runtime, test.runtime_binding, test.project)
    snapshots(test)
    identity = build.source_identity(test.runtime, test.runtime_binding)
    assert identity == port.source_identity(test.runtime, test.runtime_binding, test.project)
    assert set(identity['modified_files']) == {'runtime/src/inventory_probe.cpp', 'runtime/include/added.hpp'}
    assert len(identity['source_files']) > len(identity['modified_files'])
    assert 'runtime/include/inventory_probe.hpp' in port.verified_source_files(identity)
    assert 'runtime/include/at1_resource_manifest.hpp' not in port.verified_source_files(identity)


def test_source_export_handles_existing_generated_docs_and_committed_modules(source_export):
    test = source_export
    for name in ('SOURCE-BUILD.md', 'NOTICES.md'):
        ep.put(test.project, name, 'stale previously generated documentation\n')
    result = port.export(args(test))
    assert result['status'] == 'exported'
    assert result['kind'] == 'source'
    assert result['game_launched'] is False
    assert port.verify_archive(test.destination)['sha256'] == result['sha256']
    with zipfile.ZipFile(test.destination) as archive:
        manifest = json.loads(archive.read('package-manifest.json'))
        runtime = manifest['provenance']['runtime_source']
        assert runtime['modified_files'] == {}
        assert runtime['source_files']['runtime/include/inventory_probe.hpp'] == port.digest(
            test.runtime / 'runtime/include/inventory_probe.hpp')
        for name in ('at1_resource_manifest.hpp', 'at1_resource_identity.hpp'):
            public = 'native/' + name
            assert manifest['provenance']['canonical_native_sources'][public] == port.digest(test.project / public)
            assert archive.read(public) == (test.project / public).read_bytes()
            assert 'runtime/include/' + name not in runtime['source_files']
            assert 'upstream/runtime/runtime/include/' + name not in archive.namelist()
        assert b'stale previously generated' not in archive.read('SOURCE-BUILD.md')
        assert b'stale previously generated' not in archive.read('NOTICES.md')


@pytest.mark.parametrize('member', [
    'config/game-bindings/slps-25604-ui.json', 'tools/game_source_bindings.py',
    'config/native-resource-profile.json', 'native/at1_resource_manifest.hpp', 'native/at1_resource_identity.hpp',
    'native/at1_native_ui.hpp', 'native/at1_native_ui_bridge.hpp',
    'native/at1_text_renderer.hpp', 'native/at1_ui_canvas.hpp',
])
def test_source_export_refuses_missing_profile_header_or_validator(source_export, member):
    test = source_export
    (test.project / member).unlink()
    with pytest.raises((ValueError, OSError)):
        port.export(args(test))
    assert not test.destination.exists()


def malformed_ui_profile(path, alteration):
    if alteration == 'duplicate':
        # Everything except the repeated key is valid. A plain json.loads
        # would keep the later original ID and silently accept this document.
        return b'{"id":"duplicate",' + path.read_bytes().lstrip()[1:]
    return b'{"id":"missing-all-bindings"}\n'


@pytest.mark.parametrize('alteration', ['missing-fields', 'duplicate'])
def test_source_export_requires_the_same_strict_ui_profile_as_instrumenter(source_export, alteration):
    test = source_export
    path = test.project / build.UI_PROFILE_SOURCE
    path.write_bytes(malformed_ui_profile(path, alteration))
    with pytest.raises(ValueError, match='profile|duplicate|fields'):
        port.export(args(test))
    assert not test.destination.exists()


@pytest.mark.parametrize('alteration', ['missing-fields', 'duplicate'])
def test_source_archive_strictly_parses_ui_profile_even_with_rehashed_provenance(source_export, alteration):
    test = source_export
    port.export(args(test))
    name = build.UI_PROFILE_SOURCE
    data = malformed_ui_profile(test.project / name, alteration)
    value = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
    def rebind(manifest):
        ui = manifest['provenance']['ui_source_profile']
        ui['sources'][name] = value
        ui['profile']['sha256'] = value['sha256']
        ui['profile']['id'] = json.loads(data)['id']
    with pytest.raises(ValueError, match='profile|duplicate|fields'):
        port.verify_archive(rewrite_archive(test, {name: data}, rebind))


@pytest.mark.parametrize('member', [
    'config/game-bindings/slps-25604-ui.json', 'tools/game_source_bindings.py',
    'config/native-resource-profile.json', 'native/at1_resource_manifest.hpp', 'native/at1_resource_identity.hpp',
    'native/at1_native_ui.hpp', 'native/at1_native_ui_bridge.hpp',
    'native/at1_text_renderer.hpp', 'native/at1_ui_canvas.hpp',
])
def test_source_archive_refuses_missing_dependency_with_consistent_member_hashes(source_export, member):
    test = source_export
    port.export(args(test))
    with pytest.raises(ValueError):
        port.verify_archive(rewrite_archive(test, {member: None}))


def test_source_archive_cannot_drop_ui_profile_provenance_and_profile_together(source_export):
    test = source_export
    port.export(args(test))
    altered = rewrite_archive(test, {'config/game-bindings/slps-25604-ui.json': None},
                              lambda manifest: manifest['provenance'].pop('ui_source_profile'))
    with pytest.raises(ValueError, match='UI|profile'):
        port.verify_archive(altered)


@pytest.mark.parametrize('alteration', ['change', 'remove', 'add'])
def test_source_archive_checks_full_scoped_inventory(source_export, alteration):
    test = source_export
    port.export(args(test))
    member = 'upstream/runtime/runtime/src/inventory_probe.cpp'
    if alteration == 'remove':
        changes = {member: None}
    elif alteration == 'add':
        changes = {str(Path(member).parent / 'unbound.cpp'): b'// not in source identity\n'}
    else:
        changes = {member: b'// differs from verified source identity\n'}
    with pytest.raises(ValueError, match='source|inventory|binding'):
        port.verify_archive(rewrite_archive(test, changes))


@pytest.mark.parametrize('field,value', [
    ('revision', '0' * 40), ('diff_sha256', '0' * 64),
    ('root_prefix', 'upstream/other'), ('manifest_sha256', '0' * 64),
])
def test_source_archive_checks_canonical_identity_digest(source_export, field, value):
    test = source_export
    port.export(args(test))
    def alter(manifest):
        manifest['provenance']['runtime_source'][field] = value
    with pytest.raises(ValueError, match='source|identity|binding|manifest'):
        port.verify_archive(rewrite_archive(test, change_manifest=alter))


@pytest.mark.parametrize('alteration', ['header', 'profile'])
def test_resource_manifest_gate_refuses_changed_generation_inputs(source_export, alteration):
    test = source_export
    original = build.resource_manifest_binding(test.project)
    assert original['format'] == 'at1-resource-manifest-v1'
    if alteration == 'header':
        path = test.project / 'native/at1_resource_manifest.hpp'
        path.write_bytes(path.read_bytes() + b'// changed generated header\n')
    else:
        path = test.project / 'config/native-resource-profile.json'
        record = json.loads(path.read_text())
        record['loader']['minimum_allocation'] += 16
        path.write_text(json.dumps(record))
    with pytest.raises(ValueError, match='manifest'):
        build.resource_manifest_binding(test.project)


@pytest.mark.parametrize('alteration', ['receipt', 'profile', 'validator'])
def test_ui_receipt_gate_binds_profile_and_validator_bytes(tmp_path, alteration):
    # This local receipt fixture isolates the gate. Actual AOT instrumentation
    # and instruction checks are exercised in test_game_source_bindings.py.
    project = tmp_path / 'project'
    for name in (build.UI_PROFILE_SOURCE, build.UI_PROFILE_VALIDATOR):
        ep.put(project, name, (ROOT / name).read_bytes())
    expected = build.ui_source_profile(project)
    generated = tmp_path / 'generated'
    record = {'source_profile': expected, 'input': {
        'profile_id': expected['id'], 'profile_sha256': expected['sha256']}}
    path = ep.json_put(generated, 'at1-ui-instrumentation.json', record)
    native = {'ui_text_hooks': {'receipt': build.file_binding(path), 'source_profile': expected}}
    accepted = build.validate_ui_profile_receipt(generated, native, project)
    assert accepted['profile'] == expected
    if alteration == 'receipt':
        stale = copy.deepcopy(record)
        stale['source_profile']['validator_sha256'] = '0' * 64
        ep.json_put(generated, path.name, stale)
        native['ui_text_hooks']['receipt'] = build.file_binding(path)
    elif alteration == 'profile':
        path = project / build.UI_PROFILE_SOURCE
        path.write_bytes(path.read_bytes() + b'\n')
    else:
        path = project / build.UI_PROFILE_VALIDATOR
        path.write_bytes(path.read_bytes() + b'\n')
    with pytest.raises(ValueError, match='UI source profile'):
        build.validate_ui_profile_receipt(generated, native, project)
