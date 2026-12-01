"""Canonical exporter/reader native-only contracts, invented PE/source fixtures."""
import hashlib
import json
from pathlib import Path
import shutil
import zipfile

import pytest
import test_package_port as old

port = old.port


@pytest.fixture
def fixture(monkeypatch, tmp_path):
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    monkeypatch.setenv('AGENT_OUT_DIR', str(tmp_path))
    case = old.ExportTests()
    case.setUp()
    try:
        yield case
    finally:
        case.doCleanups()


def arguments(case, player=True):
    a = port.parser().parse_args(['--player' if player else '--source-only'])
    a.project = case.project
    a.runtime_source = case.runtime
    a.runtime_binding = case.project / 'config/runtime-text-binding.json'
    a.destination = case.destination
    if player:
        for key, value in {'runtime_build': case.nb,
                           'mingw_root': case.mingw, 'sdl_root': case.sdl,
                           'wgpu_notices': case.notices}.items():
            setattr(a, key, value)
    return a


def edit_archive(case, changes=None, edit_manifest=None):
    with zipfile.ZipFile(case.destination) as z:
        files = {name: z.read(name) for name in z.namelist()}
    manifest = json.loads(files.pop('package-manifest.json'))
    for name, content in (changes or {}).items():
        if content is None:
            files.pop(name)
            manifest['files'].pop(name)
        else:
            files[name] = content
            manifest['files'][name] = {'size': len(content), 'sha256': hashlib.sha256(content).hexdigest()}
    if edit_manifest:
        edit_manifest(manifest)
    target = case.root / 'mutant.zip'
    with zipfile.ZipFile(target, 'w') as z:
        for name, content in files.items():
            z.writestr(name, content)
        z.writestr('package-manifest.json', json.dumps(manifest))
    return target


@pytest.mark.parametrize('player', [True, False])
def test_native_bundle_never_opens_external_gs_inputs(fixture, player):
    a = arguments(fixture, player)
    shutil.rmtree(fixture.gs)
    shutil.rmtree(fixture.gb)
    (fixture.project / 'config/gs-portable-source-binding.json').unlink()
    result = port.export(a)
    assert result['membership_crc_sha256_verified']
    with zipfile.ZipFile(fixture.destination) as z:
        doc = json.loads(z.read('package-manifest.json'))
        assert doc['native_only'] is True
        assert not any(n.startswith(('gs/', 'upstream/gs/', 'licenses/gs/')) for n in z.namelist())
        assert 'gs_source' not in doc['provenance'] and 'gs_binding' not in doc['provenance']
        assert 'gs' not in doc['provenance']['producer_receipts']
        if player:
            assert b'renderer=' not in z.read('config/launcher-defaults.ini')
            assert 'ArTonelico.exe' in z.namelist()
            assert 'gs/pcsx2gs.dll' not in doc['dependencies']['dynamic_loads']
        else:
            assert 'upstream/runtime/CMakeLists.txt' in z.namelist()
            assert 'MSVC + Windows SDK for GS' not in doc['dependencies']['compile_time_only']


@pytest.mark.parametrize('key,value', [('renderer', 'pcsx2'), ('gs_source', Path('/missing/gs')),
                                      ('gs_build', Path('/missing/build')), ('gs_binding', Path('/missing/binding'))])
def test_contradictory_native_request_refuses_before_publication(fixture, key, value):
    a = arguments(fixture)
    setattr(a, key, value)
    with pytest.raises(ValueError, match='retired'):
        port.export(a)
    assert not fixture.destination.exists()


@pytest.mark.parametrize('name', ['gs/foreign.dll', 'upstream/gs/foreign.cpp', 'licenses/gs/LICENSE', 'GS/foreign.dll'])
def test_retired_external_graphics_members_are_rejected_after_rehash(fixture, name):
    port.export(arguments(fixture))
    data = old.image() if name.endswith('.dll') else b'retired external graphics fixture'
    with pytest.raises(ValueError, match='native-only archive contains external GS payload'):
        port.verify_archive(edit_archive(fixture, {name: data}))


@pytest.mark.parametrize('alteration', ['flag-type', 'gs-provenance', 'renderer', 'missing-runtime', 'downgrade'])
def test_native_archive_is_not_an_escape_from_dependency_or_provenance_checks(fixture, alteration):
    port.export(arguments(fixture))
    changes, mutate = {}, None
    if alteration == 'flag-type':
        mutate = lambda m: m.update(native_only='true')
    elif alteration == 'gs-provenance':
        mutate = lambda m: m['provenance'].update(gs_source={})
    elif alteration == 'renderer':
        with zipfile.ZipFile(fixture.destination) as z:
            changes['config/launcher-defaults.ini'] = z.read('config/launcher-defaults.ini')+ b'\nrenderer=pcsx2\n'
    elif alteration == 'missing-runtime':
        changes['ArTonelico.exe'] = None
    else:
        mutate = lambda m: m.pop('native_only')
    with pytest.raises((ValueError, KeyError)):
        port.verify_archive(edit_archive(fixture, changes, mutate))


def test_native_source_omits_unused_external_binding(fixture):
    (fixture.project / 'config/gs-portable-source-binding.json').write_text('unused foreign broken metadata')
    port.export(arguments(fixture, player=False))
    with zipfile.ZipFile(fixture.destination) as z:
        assert 'config/gs-portable-source-binding.json' not in z.namelist()


def test_verify_mode_cannot_be_overridden_by_cli(fixture, capsys):
    port.export(arguments(fixture))
    with pytest.raises(SystemExit):
        port.parser().parse_args(['--verify', str(fixture.destination), '--native-only'])


def test_native_cli_requires_no_gs_flags(fixture, capsys):
    a = arguments(fixture)
    argv = ['--player', '--check', '--destination', str(a.destination)]
    for name in ('project', 'runtime_source', 'runtime_binding', 'runtime_build',
                 'mingw_root', 'sdl_root', 'wgpu_notices'):
        argv += ['--' + name.replace('_', '-'), str(getattr(a, name))]
    assert port.main(argv) == 0
    assert json.loads(capsys.readouterr().out)['status'] == 'checked-only'
    assert not fixture.destination.exists()
