"""Component PLAYER/SOURCE seam with the real producer and invented game bytes."""
import configparser
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile

import pytest

import test_component_data_import as importer_fixture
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
    case = base.ExportTests()
    try:
        case.setUp()
        input_dir = case.root / 'imported components with spaces'
        produced = importer_fixture.cd.build_component_data(iso, input_dir)
        iso.unlink()  # neither PLAYER export nor verification can borrow the ISO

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
            case.native_receipt.setdefault('canonical_native_sources', {})[public] = hashlib.sha256(code).hexdigest()
        launcher_name = 'native/port_launcher.cpp'
        launcher = base.put(case.project, launcher_name, 'const char* layout = "disc.at1layout";\n')
        elf = port.digest(input_dir / 'boot.elf')
        case.native_receipt['elf_sha256'] = elf
        case.launcher_receipt['accepted_elf_sha256'] = elf
        case.launcher_receipt['source_files'][launcher_name] = port.digest(launcher)

        case.launcher_receipt['game_data'] = {'magic': 'AT1LAY01', 'requires': ['boot.elf', 'disc.at1layout']}
        base.json_put(case.lb, 'launcher-build.json', case.launcher_receipt)
        for name in ('host/game_data_boot.hpp', 'runtime/src/disc.cpp', 'runtime/include/ps2/disc.hpp'):
            base.put(case.runtime, name, (base.PROJECT / 'upstream/runtime' / name).read_bytes())
        with (case.runtime / 'CMakeLists.txt').open('a') as cmake:
            cmake.write('add_library(layout runtime/src/at1_game_data_layout.cpp)\n')
        case.rebind_runtime_receipt()
        yield case, input_dir, {'game-data/' + row['path']: {'size': row['size'], 'sha256': row['sha256']}
                                for row in produced['files']}
    finally:
        case.doCleanups()


def export_data(case, data, *extra, **kwargs):
    return case.call('--game-data', str(data), *extra, **kwargs)


def test_player_exports_exact_component_inventory_and_native_defaults(component):
    case, data, files = component
    base.put(data, 'fonts.at1res', b'separately gated, must not leak into this PLAYER')
    base.put(data, 'fonts.at1res.d/private.bin', b'not implicitly exported')
    result = export_data(case, data)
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
        assert 'iso' not in cfg['launcher']
    assert port.verify_archive(case.destination)['provenance']['game_data'] == record


def test_retail_sized_members_need_one_inflate_and_keep_crc(component, monkeypatch):
    case, data, _ = component
    export_data(case, data)
    target = 'game-data/assets/RPK.BIN'
    opens = []
    open_member = zipfile.ZipFile.open
    def counted(archive, name, *args, **kwargs):
        if getattr(name, 'filename', name) == target:
            opens.append(target)
        return open_member(archive, name, *args, **kwargs)
    monkeypatch.setattr(zipfile.ZipFile, 'open', counted)
    assert port.verify_archive(case.destination)['membership_crc_sha256_verified']
    assert opens == [target]
    # Alter only the central-directory CRC. The member bytes and manifest SHA
    # still match, so rejection must come from ZipExtFile's own CRC check.
    contents = bytearray(case.destination.read_bytes())
    with zipfile.ZipFile(case.destination) as archive:
        pos = archive.start_dir
        for info in archive.infolist():
            assert contents[pos:pos + 4] == b'PK\x01\x02'
            if info.filename == target:
                contents[pos + 16] ^= 1
                break
            pos += 46 + sum(int.from_bytes(contents[pos+i:pos+i+2], 'little') for i in (28, 30, 32))
        else:
            pytest.fail('missing component')
    bad = case.root / 'bad-crc.zip'
    bad.write_bytes(contents)
    with pytest.raises(zipfile.BadZipFile, match='CRC'):
        port.verify_archive(bad)


def test_source_binds_tools_and_readers_without_including_component_tree(component, disc):
    case, data, files = component
    shutil.copytree(data, case.project / 'docs/import scratch')
    base.put(case.project, 'docs/old import/disc.at1pak', b'AT1PAK01 private input')
    base.put(case.project, 'docs/old import/manifest.json', b'{"format":"AT1PAK01"}')
    result = case.call(source=True)
    assert set(result['provenance']['component_data_tools']) == set(TOOLS)
    with zipfile.ZipFile(case.destination) as archive:
        names = set(archive.namelist())
        assert {*TOOLS, *MIRRORS, *('upstream/runtime/' + n for n in MIRRORS.values())} <= names
        assert not any(Path(n).name.startswith('at1_game_data_pak.') for n in names)
        assert not any(n.startswith(('docs/import scratch/', 'docs/old import/', 'game-data/')) for n in names)
        extracted = case.root / 'relocated SOURCE'
        archive.extractall(extracted)
    _, logical, _ = disc
    iso = base.put(case.root, 'offline input.iso', logical)
    pak = case.root / 'offline input.at1pak'
    importer_fixture.write_pak(iso, pak)
    for source in (iso, pak):
        before = port.binding(source)
        converted = case.root / (source.suffix + ' converted')
        imported = json.loads(subprocess.check_output([
            sys.executable, '-B', 'tools/build_component_data.py', '--source', str(source),
            '--destination', str(converted)], cwd=extracted, text=True))
        assert {f'game-data/{row["path"]}': {'size': row['size'], 'sha256': row['sha256']}
                for row in imported['files']} == files
        assert port.binding(source) == before
    for member in ('tools/asset_filesystem.py', 'native/at1_game_data_layout.hpp',
                   'upstream/runtime/runtime/src/at1_game_data_layout.cpp'):
        with pytest.raises(ValueError, match='required archive inventory missing'):
            port.verify_archive(case.rewrite_archive({member: None}))
    with pytest.raises(ValueError, match='runtime consumer binding mismatch'):
        port.verify_archive(case.rewrite_archive({'upstream/runtime/host/game_data_boot.hpp': b'unbound consumer'}))


def test_missing_runtime_or_launcher_component_support_refuses_export(component):
    case, data, _ = component
    sources = case.native_receipt['canonical_native_sources']
    original = sources.pop('native/at1_game_data_layout.cpp')
    base.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    assert 'producer/source support missing' in export_data(case, data, '--check', success=False)['error']
    sources['native/at1_game_data_layout.cpp'] = original
    base.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    for stale in (None, {'magic': {'disc.at1layout': 'AT1LAY01', 'disc.at1pak': 'AT1PAK01'},
                         'requires': ['boot.elf', 'disc.at1layout or disc.at1pak']}):
        case.launcher_receipt['game_data'] = stale
        base.json_put(case.lb, 'launcher-build.json', case.launcher_receipt)
        assert 'launcher producer support missing' in export_data(case, data, '--check', success=False)['error']
    assert not case.destination.exists()


def test_mixed_and_unlisted_component_inputs_fail_closed(component):
    case, data, _ = component
    pak = base.put(data, 'disc.at1pak', b'AT1PAK01 must not be used as fallback')
    assert 'PAK/ISO cannot be bundled' in export_data(case, data, '--check', success=False)['error']
    pak.unlink()
    base.put(data, 'audio/extra.AFS', b'unlisted payload')
    assert 'roster' in export_data(case, data, '--check', success=False)['error']
    assert not case.destination.exists()


def test_archive_refuses_missing_or_extra_components_despite_matching_outer_inventory(component):
    case, data, _ = component
    export_data(case, data)
    for member, value, message in (('game-data/assets/RPK.BIN', None, 'layout member binding mismatch'),
                                   ('game-data/disc.at1pak', b'AT1PAK01 unlisted', 'retired PAK/ISO archive member'),
                                   ('game-data/system/foreign.bin', b'extra', 'archive inventory mismatch')):
        def rebind(manifest):
            record = manifest['provenance']['game_data']
            record['files'] = {n: v for n, v in manifest['files'].items() if n.startswith('game-data/')}
        rewritten = case.rewrite_archive({member: value}, rebind)
        with pytest.raises(ValueError, match=message):
            port.verify_archive(rewritten)


def test_archive_rehash_of_all_file_bindings_does_not_bypass_logical_sha(component):
    case, data, _ = component
    export_data(case, data)
    payload = 'assets/RPK.BIN'
    raw = (data / payload).read_bytes()
    changed = bytes([raw[0] ^ 1]) + raw[1:]
    new_sha = hashlib.sha256(changed).hexdigest()
    layout = (data / 'disc.at1layout').read_bytes().replace(hashlib.sha256(raw).hexdigest().encode(), new_sha.encode())
    imported = json.loads((data / 'manifest.json').read_bytes())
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
