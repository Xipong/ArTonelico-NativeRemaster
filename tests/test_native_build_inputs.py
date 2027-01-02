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
            # Keep the fixture's read-only Git objects out of the exported
            # tree. Let TemporaryDirectory clean them up portably on Windows.
            (old / '.git').rename(test.root / (label + '-git-metadata'))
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
        for name in ('tools/native_ui_plan.py', 'tools/game_source_bindings.py',
                     'tools/source_tree_binding.py', 'tools/native_sources.py',
                     'config/game-bindings/slps-25604-ui.json'):
            ep.put(test.project, name, (ROOT / name).read_bytes())
        slice_tools = port.SLICE_TOOLS
        for name in (*slice_tools, *build.texture_label_source_files(ROOT)):
            ep.put(test.project, name, (ROOT / name).read_bytes())
        for name in port.ADX_SOURCES:
            ep.put(test.runtime, name, (ROOT / 'upstream/runtime' / name).read_bytes())
        ep.put(test.runtime, 'core/host/music_capture_file.hpp', (ROOT/'upstream/runtime/core/host/music_capture_file.hpp').read_bytes())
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


def test_core_scene_sources_require_their_linked_targets():
    runtime = ROOT / 'upstream/runtime'
    root, core, scene, adapter = ((runtime / name).read_text(encoding='utf-8') for name in (
        'CMakeLists.txt', port.CORE_AUDIO_CMAKE, port.CORE_SCENE_CMAKE, port.ADAPTER_SCENE_CMAKE))
    renderer = 'core/engine/scene_renderer.cpp'
    geometry = 'core/engine/hse_geometry.cpp'
    for member in (renderer, geometry):
        assert port.runtime_cpp_attached(member, root, core, scene, adapter)
        removed = scene.replace(Path(member).name, 'other.cpp')
        assert not port.runtime_cpp_attached(member, root, core, removed, adapter)
    detached = root.replace('$<TARGET_OBJECTS:at1_engine_objects>', '')
    assert not port.runtime_cpp_attached(geometry, detached, core, scene, adapter)
    assert port.runtime_cpp_attached(renderer, detached, core, scene, adapter)
    assert not port.runtime_cpp_attached(renderer, root.replace('ps2_attach_effect_renderer(',
                                                               '# ps2_attach_effect_renderer('), core, scene, adapter)


def test_source_export_preserves_build_guide_and_refreshes_distribution_notices(source_export):
    test = source_export
    guide = '# Current build guide\n\n## Toolchain\n\nMaintained commands and anchors.\n'.encode()
    ep.put(test.project, 'SOURCE-BUILD.md', guide)
    ep.put(test.project, 'NOTICES.md', 'stale previously generated documentation\n')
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
        assert archive.read('SOURCE-BUILD.md') == guide
        assert b'stale previously generated' not in archive.read('NOTICES.md')


@pytest.mark.parametrize('member', [
    'config/game-bindings/slps-25604-ui.json', 'tools/game_source_bindings.py',
    'config/native-resource-profile.json', 'native/at1_resource_manifest.hpp', 'native/at1_resource_identity.hpp',
    'native/at1_native_ui.hpp',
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
    'native/at1_native_ui.hpp',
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
    if alteration == 'header':
        path = test.project / 'native/at1_resource_manifest.hpp'
        path.write_bytes(path.read_bytes() + b'// changed generated header\n')
    else:
        path = test.project / 'config/native-resource-profile.json'
        record = json.loads(path.read_text())
        record['loader']['minimum_allocation'] += 16
        path.write_text(json.dumps(record))
    result = subprocess.run([sys.executable, '-B', ROOT / 'tools/package_port.py', '--source-only',
                             '--project', test.project, '--runtime-source', test.runtime,
                             '--runtime-binding', test.runtime_binding, '--destination', test.destination],
                            capture_output=True, text=True)
    assert result.returncode != 0
    assert 'manifest' in json.loads(result.stdout)['error'].lower()
    assert not test.destination.exists()
