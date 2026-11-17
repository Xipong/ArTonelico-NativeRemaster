"""Component PLAYER/SOURCE seam with the real producer and invented game bytes."""
import configparser
import hashlib
import json
import re
import shutil
from typing import Any
import zipfile

import pytest

import test_component_data_import as importer_fixture
import test_game_data_package as pak_fixture
import test_package_port as base

# Reuse the producer suite's synthetic ISO without sharing output directories.
disc = importer_fixture.disc
port = base.port
TOOLS = ('tools/build_component_data.py', 'tools/asset_filesystem.py',
         'tools/at1_pak.py', 'tools/build_game_data.py')
MIRRORS = {'native/at1_game_data_layout.hpp': 'runtime/include/at1_game_data_layout.hpp',
           'native/at1_game_data_layout.cpp': 'runtime/src/at1_game_data_layout.cpp'}


@pytest.fixture
def component(disc):
    iso, logical_bytes, sources = disc
    case: Any = pak_fixture.GameDataPackageTests()
    try:
        case.setUp()
        input_dir = case.root / 'imported components with spaces'
        produced = importer_fixture.cd.build_component_data(iso, input_dir)
        iso.unlink()  # neither PLAYER export nor verification can borrow the ISO
        case.data = input_dir
        for name in TOOLS:
            source = (base.PROJECT / name).read_text()
            if name == 'tools/build_game_data.py':
                # The exporter is a subprocess: point its bound producer at the
                # same synthetic identity as the in-process producer fixture.
                identity = {'ISO_BYTES': len(logical_bytes),
                            'ISO_SHA256': hashlib.sha256(logical_bytes).hexdigest(),
                            'ELF_SHA256': hashlib.sha256(sources['boot.elf'][1]).hexdigest()}
                for key, value in identity.items():
                    source, count = re.subn(rf'^{key} = .+$', f'{key} = {value!r}', source, flags=re.M)
                    assert count == 1
            base.put(case.project, name, source)
        for public, staged in MIRRORS.items():
            code = (base.PROJECT / public).read_bytes()
            base.put(case.project, public, code)
            base.put(case.runtime, staged, code)
            case.native_receipt['canonical_native_sources'][public] = hashlib.sha256(code).hexdigest()
        launcher_name = 'native/port_launcher.cpp'
        launcher = base.put(case.project, launcher_name, 'const char* layout = "disc.at1layout";\n')
        elf = port.digest(input_dir / 'boot.elf')
        case.native_receipt['elf_sha256'] = elf
        case.launcher_receipt['accepted_elf_sha256'] = elf
        case.launcher_receipt['source_files'][launcher_name] = port.digest(launcher)

        case.launcher_receipt['game_data'] = {'magic': {'disc.at1layout': 'AT1LAY01', 'disc.at1pak': 'AT1PAK01'}}
        base.json_put(case.lb, 'launcher-build.json', case.launcher_receipt)
        with (case.runtime / 'CMakeLists.txt').open('a') as cmake:
            cmake.write('add_library(layout runtime/src/at1_game_data_layout.cpp)\n')
        base.ExportTests.rebind_runtime_receipt(case)
        yield case, {'game-data/' + row['path']: {'size': row['size'], 'sha256': row['sha256']}
                     for row in produced['files']}
    finally:
        case.doCleanups()


def test_player_exports_exact_component_inventory_and_native_defaults(component):
    case, files = component
    base.put(case.data, 'fonts.at1res', b'separately gated, must not leak into this PLAYER')
    base.put(case.data, 'fonts.at1res.d/private.bin', b'not implicitly exported')
    result = case.export_data()
    assert result['membership_crc_sha256_verified'] and not result['game_launched']
    record = result['provenance']['game_data']
    assert record['format'] == 'at1-native-component-data-v1'
    assert record['files'] == files
    assert set(record['producer_sources']) == set(TOOLS)
    with zipfile.ZipFile(case.destination) as archive:
        assert {n for n in archive.namelist() if n.startswith('game-data/')} == files.keys()
        cfg = configparser.ConfigParser()
        cfg.read_string(archive.read('config/launcher-defaults.ini').decode())
        assert cfg['launcher']['renderer'] == 'native'
        assert cfg['launcher']['iso'] == ''
    assert port.verify_archive(case.destination)['provenance']['game_data'] == record


def test_source_binds_tools_and_readers_without_including_component_tree(component):
    case, _ = component
    shutil.copytree(case.data, case.project / 'docs/import scratch')
    result = case.call(source=True)
    assert set(result['provenance']['component_data_tools']) == set(TOOLS)
    with zipfile.ZipFile(case.destination) as archive:
        names = set(archive.namelist())
        assert {*TOOLS, *MIRRORS, *('upstream/runtime/' + n for n in MIRRORS.values())} <= names
        assert not any(n.startswith(('docs/import scratch/', 'game-data/')) for n in names)
    for member in ('tools/asset_filesystem.py', 'native/at1_game_data_layout.hpp',
                   'upstream/runtime/runtime/src/at1_game_data_layout.cpp'):
        with pytest.raises(ValueError, match='required archive inventory missing'):
            port.verify_archive(case.rewrite_archive({member: None}))
    with pytest.raises(ValueError, match='runtime consumer binding mismatch'):
        port.verify_archive(case.rewrite_archive({'upstream/runtime/host/game_data_boot.hpp': b'unbound consumer'}))


def test_missing_runtime_or_launcher_component_support_refuses_export(component):
    case, _ = component
    sources = case.native_receipt['canonical_native_sources']
    original = sources.pop('native/at1_game_data_layout.cpp')
    base.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    assert 'producer/source support missing' in case.export_data('--check', success=False)['error']
    sources['native/at1_game_data_layout.cpp'] = original
    base.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    case.launcher_receipt.pop('game_data')
    base.json_put(case.lb, 'launcher-build.json', case.launcher_receipt)
    assert 'launcher producer support missing' in case.export_data('--check', success=False)['error']
    assert not case.destination.exists()


def test_mixed_and_unlisted_component_inputs_fail_closed(component):
    case, _ = component
    pak = base.put(case.data, 'disc.at1pak', b'AT1PAK01 must not be used as fallback')
    assert 'mixed component/PAK' in case.export_data('--check', success=False)['error']
    pak.unlink()
    base.put(case.data, 'audio/extra.AFS', b'unlisted payload')
    assert 'roster' in case.export_data('--check', success=False)['error']
    assert not case.destination.exists()


def test_archive_refuses_missing_or_extra_components_despite_matching_outer_inventory(component):
    case, _ = component
    case.export_data()
    for member, value, message in (('game-data/assets/RPK.BIN', None, 'layout member binding mismatch'),
                                   ('game-data/disc.at1pak', b'AT1PAK01 unlisted', 'archive inventory mismatch'),
                                   ('game-data/system/foreign.bin', b'extra', 'archive inventory mismatch')):
        def rebind(manifest):
            record = manifest['provenance']['game_data']
            record['files'] = {n: v for n, v in manifest['files'].items() if n.startswith('game-data/')}
        rewritten = case.rewrite_archive({member: value}, rebind)
        with pytest.raises(ValueError, match=message):
            port.verify_archive(rewritten)


def test_archive_rehash_of_all_file_bindings_does_not_bypass_logical_sha(component):
    case, _ = component
    case.export_data()
    payload = 'assets/RPK.BIN'
    raw = (case.data / payload).read_bytes()
    changed = bytes([raw[0] ^ 1]) + raw[1:]
    new_sha = hashlib.sha256(changed).hexdigest()
    layout = (case.data / 'disc.at1layout').read_bytes().replace(hashlib.sha256(raw).hexdigest().encode(), new_sha.encode())
    imported = json.loads((case.data / 'manifest.json').read_bytes())
    for row in imported['files']:
        if row['path'] == payload:
            row['sha256'] = new_sha
        if row['path'] == 'disc.at1layout':
            row['sha256'] = hashlib.sha256(layout).hexdigest()
    changes = {'game-data/' + payload: changed, 'game-data/disc.at1layout': layout,
               'game-data/manifest.json': json.dumps(imported).encode()}

    def rebind(manifest):
        for name in changes:
            manifest['provenance']['game_data']['files'][name] = manifest['files'][name]

    with pytest.raises(ValueError, match='logical SHA-256 mismatch'):
        port.verify_archive(case.rewrite_archive(changes, rebind))
