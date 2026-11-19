"""Refusal controls for retired runtime data, using synthetic package fixtures."""
from pathlib import Path
import subprocess
import sys

import pytest
import test_package_port as base

port = base.port


@pytest.fixture
def package_case():
    case = base.ExportTests()
    try:
        case.setUp()
        yield case
    finally:
        case.doCleanups()


@pytest.mark.parametrize('mode', ['--player', '--source-only'])
def test_export_cli_has_no_iso_option(mode):
    result = subprocess.run([sys.executable, '-B', str(base.PROJECT / 'tools/package_port.py'),
                             mode, '--iso', 'original.iso'], capture_output=True, text=True)
    assert result.returncode == 2
    assert 'unrecognized arguments: --iso' in result.stderr


@pytest.mark.parametrize('name', ['disc.at1pak', 'original.ISO'])
def test_legacy_input_directory_is_not_a_player_bundle(package_case, name):
    root = package_case.root / 'legacy'
    base.put(root, 'boot.elf', b'invented boot')
    base.put(root, name, b'AT1PAK01 invented legacy fixture')
    base.put(root, 'manifest.json', '{"schema": 1}')
    result = package_case.call('--game-data', str(root), '--check', success=False)
    assert 'import with build_component_data.py' in result['error']
    assert not package_case.destination.exists()


def test_source_export_refuses_retired_runtime_binding(package_case):
    case = package_case
    (case.runtime / 'CMakeLists.txt').write_text('add_library(data runtime/src/at1_game_data_pak.cpp)\n')
    case.rebind_runtime_receipt()
    assert 'retired AT1PAK runtime consumer' in case.call('--check', source=True, success=False)['error']
    (case.runtime / 'CMakeLists.txt').write_text('add_library(data runtime/src/disc.cpp)\n')
    base.put(case.runtime, 'runtime/src/disc.cpp', b'// Old ISO-only consumer with no PAK reader\n')
    case.rebind_runtime_receipt()
    assert 'native source absent from runtime CMake consumer' in case.call('--check', source=True, success=False)['error']
    assert not case.destination.exists()


def test_source_readback_refuses_legacy_data_and_runtime_reader(package_case):
    package_case.call(source=True)
    targets = {'native/private.at1pak': 'non-source archive member',
               'native/original.ISO': 'non-source archive member',
               'native/disc.at1layout': 'non-source archive member',
               'native/at1_game_data_pak.cpp': 'retired AT1PAK runtime consumer'}
    for name, message in targets.items():
        with pytest.raises(ValueError, match=message):
            port.verify_archive(package_case.rewrite_archive({name: b'invented content'}))


def test_old_iso_default_is_refused_on_export_and_readback(package_case):
    case = package_case
    name = Path('config/launcher-defaults.ini')
    old = (case.project / name).read_bytes() + b'iso=original.iso\n'
    case.call()
    with pytest.raises(ValueError, match='retired ISO archive launcher defaults'):
        port.verify_archive(case.rewrite_archive({name.as_posix(): old}))
    case.destination.unlink()
    base.put(case.project, name.as_posix(), old)
    assert 'no ISO key' in case.call('--check', success=False)['error']
    assert not case.destination.exists()
