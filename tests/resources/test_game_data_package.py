"""Refusal controls for retired runtime data, using synthetic package fixtures."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))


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


@pytest.mark.parametrize('name', ['disc.at1pak', 'original.ISO'])
def test_legacy_input_directory_is_not_a_player_bundle(package_case, name):
    root = package_case.root / 'legacy'
    base.put(root, 'boot.elf', b'invented boot')
    base.put(root, name, b'AT1PAK01 invented legacy fixture')
    base.put(root, 'manifest.json', '{"schema": 1}')
    result = package_case.call('--game-data', str(root), '--check', success=False)
    assert 'import with build_component_data.py' in result['error']
    assert not package_case.destination.exists()


def test_source_readback_excludes_game_data(package_case):
    package_case.call(source=True)
    targets = {'native/private.at1pak': 'non-source archive member',
               'native/original.ISO': 'non-source archive member',
               'native/disc.at1layout': 'non-source archive member',
               'native/memory.at1data': 'non-source archive member',
               'native/items.at1db': 'non-source archive member'}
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
