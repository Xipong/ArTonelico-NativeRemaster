"""Component PLAYER/SOURCE seam with the real producer and invented game bytes."""
import configparser
import contextlib
import hashlib
import io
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
         'tools/at1_pak.py', 'tools/build_game_data.py', 'tools/install_stream_audio.py', 'tools/install_rpk_assets.py')
MIRRORS = {'native/at1_game_data_layout.hpp': 'native/at1_game_data_layout.hpp',
           'native/at1_game_data_layout.cpp': 'native/at1_game_data_layout.cpp',
           'native/at1_installed_stream.hpp': 'runtime/include/at1_installed_stream.hpp',
           'native/at1_installed_rpk.hpp': 'runtime/include/at1_installed_rpk.hpp'}


@pytest.fixture
def component(disc, monkeypatch):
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
            if name == 'tools/install_stream_audio.py' and importer_fixture.cd.streams.COMPONENT_PATH in sources:
                for key in ('COMPONENT_OFFSET', 'ARCHIVE_BYTES', 'ARCHIVE_SHA256', 'COUNT', 'COMPAT_BYTES', 'COMPAT_SHA256'):
                    value = getattr(importer_fixture.cd.streams, key)
                    source, count = re.subn(rf'^{key} = .+$', f'{key} = {value!r}', source, flags=re.M)
                    assert count == 1
            if name == 'tools/install_rpk_assets.py' and importer_fixture.cd.rpk.ELF_SHA256 == importer_fixture.cd.ELF_SHA256:
                *_, profile = importer_fixture.invented_rpk(sources['boot.elf'][1][:96])
                for key, value in profile.items():
                    source, count = re.subn(rf'^{key} = .+$', f'{key} = {value!r}', source, flags=re.M)
                    assert count == 1
            base.put(case.project, name, source)
        for public, staged in MIRRORS.items():
            code = (base.PROJECT / public).read_bytes()
            base.put(case.project, public, code)
            if public != staged:
                base.put(case.runtime, staged, code)
            case.native_receipt.setdefault('canonical_native_sources', {})[public] = hashlib.sha256(code).hexdigest()
        launcher_name = 'native/port_launcher.cpp'
        launcher = base.put(case.project, launcher_name, 'const char* layout = "disc.at1layout";\n')
        elf = port.digest(input_dir / 'boot.elf')
        case.native_receipt['entrypoint_source_files'][launcher_name] = port.digest(launcher)
        for name in ('host/game_data_boot.hpp', 'runtime/src/disc.cpp', 'runtime/include/ps2/disc.hpp'):
            base.put(case.runtime, name, (base.PROJECT / 'upstream/runtime' / name).read_bytes())
        with (case.runtime / 'CMakeLists.txt').open('a') as cmake:
            cmake.write('add_library(layout ${AT1_NATIVE_SOURCE_DIR}/at1_game_data_layout.cpp ${AT1_NATIVE_SOURCE_DIR}/at1_game_data_layout.hpp)\n')
        from native_package_profile_fixture import bind_invented_elf
        bind_invented_elf(case, port, elf, base.json_put)
        # All policy and hash checks stay live; only the exact retail identity
        # is replaced at this component-format seam with the invented input.
        monkeypatch.setattr(port, 'RESOURCE_ELF_SHA', elf)
        monkeypatch.setattr(case, 'call', lambda *a, **kw: component_call(case, *a, **kw))
        yield case, input_dir, {'game-data/' + row['path']: {'size': row['size'], 'sha256': row['sha256']}
                                for row in produced['files']}
    finally:
        case.doCleanups()


def component_call(case, *extra, source=False, success=True):
    argv = ['--source-only' if source else '--player']
    values = {'project': case.project, 'runtime_source': case.runtime,
              'runtime_binding': case.project / 'config/runtime-text-binding.json', 'destination': case.destination}
    if not source:
        values.update(runtime_build=case.nb, mingw_root=case.mingw, sdl_root=case.sdl, wgpu_notices=case.notices)
    for key, value in values.items():
        argv.extend(('--' + key.replace('_', '-'), str(value)))
    output = io.StringIO()
    with contextlib.redirect_stdout(output):
        status = port.main([*argv, *extra])
    case.assertEqual(status, 0 if success else 2, output.getvalue())
    return json.loads(output.getvalue())


def export_data(case, data, *extra, **kwargs):
    return case.call('--game-data', str(data), *extra, **kwargs)


def test_player_exports_exact_component_inventory_and_native_defaults(component, monkeypatch):
    case, data, files = component
    base.put(data, 'fonts.at1res', b'separately gated, must not leak into this PLAYER')
    base.put(data, 'fonts.at1res.d/private.bin', b'not implicitly exported')
    bind = port.binding
    def no_second_input_hash(path):
        assert not path.is_relative_to(data), f'importer already hashed {path}'
        return bind(path)
    monkeypatch.setattr(port, 'binding', no_second_input_hash)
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
        assert 'renderer' not in cfg['launcher']
        assert 'iso' not in cfg['launcher']
    assert port.verify_archive(case.destination)['provenance']['game_data'] == record


@pytest.mark.parametrize('when', ['after-input-validation', 'after-zip-verification'])
def test_player_does_not_publish_if_verified_component_changes(component, monkeypatch, when):
    case, data, _ = component
    path = data / 'assets/RPK.BIN'
    def mutate():
        content = path.read_bytes()
        path.write_bytes(bytes((content[0] ^ 1,)) + content[1:])
    method = 'validate_component_data_dir' if when == 'after-input-validation' else 'verify_archive'
    original = getattr(port, method)
    def mutate_after(*args):
        result = original(*args)
        mutate()
        return result
    monkeypatch.setattr(port, method, mutate_after)
    result = export_data(case, data, success=False)
    assert ('archive content hash mismatch' if when == 'after-input-validation' else 'SHA-256 differs from index') in result['error']
    assert not case.destination.exists()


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
        assert {*TOOLS, *MIRRORS, *('upstream/runtime/' + staged for public, staged in MIRRORS.items() if public != staged)} <= names
        assert 'upstream/runtime/runtime/src/at1_game_data_layout.cpp' not in names
        assert 'upstream/runtime/runtime/include/at1_game_data_layout.hpp' not in names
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
    for member in ('tools/asset_filesystem.py', 'tools/install_stream_audio.py', 'tools/install_rpk_assets.py',
                   'native/at1_game_data_layout.hpp', 'native/at1_installed_rpk.hpp',
                   'native/at1_game_data_layout.cpp'):
        with pytest.raises(ValueError, match='required archive inventory missing|archive complete runtime source inventory mismatch'):
            port.verify_archive(case.rewrite_archive({member: None}))
    with pytest.raises(ValueError, match='archive complete runtime source binding mismatch'):
        port.verify_archive(case.rewrite_archive({'upstream/runtime/host/game_data_boot.hpp': b'unbound consumer'}))


def test_missing_runtime_or_embedded_component_support_refuses_export(component):
    case, data, _ = component
    sources = case.native_receipt['canonical_native_sources']
    original = sources.pop('native/at1_game_data_layout.cpp')
    base.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    assert 'complete native producer/source inventory mismatch' in export_data(case, data, '--check', success=False)['error']
    sources['native/at1_game_data_layout.cpp'] = original
    base.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    for stale in (None, {'magic': {'disc.at1layout': 'AT1LAY01', 'disc.at1pak': 'AT1PAK01'},
                         'requires': ['boot.elf', 'disc.at1layout or disc.at1pak']}):
        case.native_receipt['entrypoint_game_data'] = stale
        base.json_put(case.nb, 'build-receipt.json', case.native_receipt)
        assert 'embedded Windows startup receipt with component data support' in export_data(case, data, '--check', success=False)['error']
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


@pytest.mark.parametrize('disc', ['split-stream'], indirect=True)
def test_native_player_writes_split_stream_and_verifies_physical_and_logical_bytes(component, monkeypatch):
    case, data, original_files = component
    streams = importer_fixture.cd.streams
    monkeypatch.setattr(port, 'installed_stream_helper', lambda: streams)
    raw, tracks, compat = importer_fixture.invented_stream()
    stream_name = 'game-data/' + streams.COMPONENT_PATH
    expected = {f'{stream_name}/{name}': content for name, content in (tracks | {streams.COMPAT_FILE: compat}).items()}
    archive = data / streams.COMPONENT_PATH
    before = archive.stat()
    args = ['--player', '--project', case.project, '--runtime-source', case.runtime,
            '--runtime-binding', case.project / 'config/runtime-text-binding.json',
            '--runtime-build', case.nb, '--mingw-root', case.mingw,
            '--sdl-root', case.sdl, '--wgpu-notices', case.notices, '--game-data', data, '--destination', case.destination]
    args = [str(value) for value in args]
    original_binding = case.native_receipt['canonical_native_sources'].pop('native/at1_installed_stream.hpp')
    base.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    assert port.main([*args, '--check']) == 2
    assert not case.destination.exists()
    case.native_receipt['canonical_native_sources']['native/at1_installed_stream.hpp'] = original_binding
    base.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    assert port.main(args) == 0
    assert (archive.stat().st_mtime_ns, archive.read_bytes()) == (before.st_mtime_ns, raw)

    extracted = case.root / 'relocated install'
    with zipfile.ZipFile(case.destination) as zipped:
        names = set(zipped.namelist())
        assert stream_name not in names and {name for name in names if name.startswith(stream_name + '/')} == set(expected)
        assert {name: zipped.read(name) for name in expected} == expected
        for name in ('manifest.json', 'disc.at1layout'):
            assert zipped.read('game-data/' + name) == (data / name).read_bytes()
        zipped.extractall(extracted)
    record = port.verify_archive(case.destination)['provenance']['game_data']['files']
    local = importer_fixture.cd.validate_component_data_dir(extracted / 'game-data')
    assert record == {'game-data/' + r['path']: {'size': r['size'], 'sha256': r['sha256']} for r in local['files']}
    assert set(record) == set(original_files) - {stream_name} | expected.keys()

    opens = []
    open_member = zipfile.ZipFile.open
    def counted(zipped, name, *args, **kwargs):
        if getattr(name, 'filename', name) in expected:
            opens.append(name)
        return open_member(zipped, name, *args, **kwargs)
    with monkeypatch.context() as m:
        m.setattr(zipfile.ZipFile, 'open', counted)
        assert port.verify_archive(case.destination)['membership_crc_sha256_verified']
        assert sorted(opens) == sorted(expected)  # CRC verification does not re-inflate tracks

    def rebind(manifest):
        manifest['provenance']['game_data']['files'] = {n: v for n, v in manifest['files'].items() if n.startswith('game-data/')}

    first = stream_name + '/first.adx'
    compat_name = stream_name + '/' + streams.COMPAT_FILE
    for changes, message in (
        ({stream_name: raw}, 'split STREAM.AFS binding mismatch'),
        ({stream_name: raw, **dict.fromkeys(expected)}, 'must ship split STREAM.AFS'),
        ({first: None}, 'split STREAM.AFS inventory mismatch'),
        ({compat_name: b'!' + compat[1:]}, 'complement SHA-256 mismatch'),
        ({first: b'!' + expected[first][1:]}, 'do not reconstruct the retail STREAM.AFS digest'),
    ):
        with pytest.raises(ValueError, match=message):
            port.verify_archive(case.rewrite_archive(changes, rebind))

    bad_track = extracted / first
    bad_track.write_bytes(b'!' + expected[first][1:])
    with pytest.raises(ValueError, match='do not reconstruct the retail STREAM.AFS digest'):
        importer_fixture.cd.validate_component_data_dir(extracted / 'game-data')


@pytest.mark.parametrize('disc', ['split-both'], indirect=True)
def test_player_exports_both_virtual_extents_and_verifies_rpk(component, disc, monkeypatch):
    case, data, original_files = component
    cd = importer_fixture.cd
    streams, rpk = cd.streams, cd.rpk
    monkeypatch.setattr(port, 'installed_stream_helper', lambda: streams)
    monkeypatch.setattr(port, 'installed_rpk_helper', lambda: rpk)
    monkeypatch.setattr(port, 'component_disc_identity', lambda: (cd.ISO_BYTES, cd.ISO_SHA256))
    _, raw, members, compat, _ = importer_fixture.invented_rpk(disc[2]['boot.elf'][1][:96])
    original_rpk = 'game-data/' + rpk.COMPONENT_PATH
    prefix = 'game-data/' + rpk.PHYSICAL_PATH + '/'
    expected = {prefix + name: body for name, body in (members | {rpk.COMPAT_FILE: compat}).items()}
    first = prefix + 'Event/open.evd'
    absent = {original_rpk, 'game-data/' + streams.COMPONENT_PATH}
    state = (data / rpk.COMPONENT_PATH).stat()
    args = port.parser().parse_args(list(map(str, [
        '--player', '--project', case.project, '--runtime-source', case.runtime,
        '--runtime-binding', case.project / 'config/runtime-text-binding.json',
        '--runtime-build', case.nb, '--mingw-root', case.mingw,
        '--sdl-root', case.sdl, '--wgpu-notices', case.notices, '--game-data', data, '--destination', case.destination,
    ])))
    # A staged/bound header alone does not prove that this build mounts RPK.
    public = 'native/at1_game_data_layout.cpp'
    layout = (case.project / public).read_bytes()
    unmounted = layout.replace(b'installed_rpk::Bank<', b'no_rpk_reader::Bank<')
    assert unmounted != layout
    for source in (unmounted, layout):
        base.put(case.project, public, source)
        case.native_receipt['canonical_native_sources'][public] = hashlib.sha256(source).hexdigest()
        case.rebind_runtime_receipt()
        if source == unmounted:
            with pytest.raises(ValueError, match='split RPK.BIN requires a bound installed runtime consumer'):
                port.prepare(args)
    assert not case.destination.exists()
    receipt = port.export(args)
    assert receipt['membership_crc_sha256_verified']
    assert (data / rpk.COMPONENT_PATH).stat().st_mtime_ns == state.st_mtime_ns
    assert (data / rpk.COMPONENT_PATH).read_bytes() == raw
    assert not (data / rpk.PHYSICAL_PATH).exists()

    extracted = case.root / 'relocated split install'
    with zipfile.ZipFile(case.destination) as zipped:
        names = set(zipped.namelist())
        assert not names & absent
        assert {name: zipped.read(name) for name in names if name.startswith(prefix)} == expected
        for name in ('manifest.json', 'disc.at1layout'):
            assert zipped.read('game-data/' + name) == (data / name).read_bytes()
        zipped.extractall(extracted)
    local = cd.validate_component_data_dir(extracted / 'game-data')
    record = receipt['provenance']['game_data']['files']
    assert record == {'game-data/' + r['path']: {'size': r['size'], 'sha256': r['sha256']} for r in local['files']}
    _, tracks, _ = importer_fixture.invented_stream()
    stream_names = {'game-data/' + streams.COMPONENT_PATH + '/' + name for name in (*tracks, streams.COMPAT_FILE)}
    assert set(record) == (original_files.keys() - absent) | expected.keys() | stream_names
    args.game_data = extracted / 'game-data'
    assert port.prepare(args)[1]['provenance']['game_data']['files'] == record

    opened = []
    open_member = zipfile.ZipFile.open
    def counted(zipped, name, *args, **kwargs):
        if name in expected:
            opened.append(name)
        return open_member(zipped, name, *args, **kwargs)
    with monkeypatch.context() as m:
        m.setattr(zipfile.ZipFile, 'open', counted)
        assert port.verify_archive(case.destination)['membership_crc_sha256_verified']
    assert sorted(opened) == sorted(expected)

    def rebind(manifest):
        manifest['provenance']['game_data']['files'] = {n: v for n, v in manifest['files'].items() if n.startswith('game-data/')}

    for changes, message in (
        ({original_rpk: raw}, 'split RPK.BIN binding mismatch'),
        ({original_rpk: raw, **dict.fromkeys(expected)}, 'must ship split RPK.BIN'),
        ({first: None}, 'split RPK.BIN inventory mismatch'),
        ({prefix + 'foreign.bin': b'extra'}, 'split RPK.BIN inventory mismatch'),
        ({prefix + rpk.COMPAT_FILE: b'!' + compat[1:]}, 'compatibility size or SHA-256'),
        ({first: b'!' + expected[first][1:]}, 'do not reconstruct the retail archive digest'),
        ({'game-data/disc.at1layout': (data / 'disc.at1layout').read_bytes().replace(cd.ISO_SHA256.encode(), b'1' * 64)},
         'split RPK.BIN logical source binding mismatch'),
    ):
        with pytest.raises(ValueError, match=message):
            port.verify_archive(case.rewrite_archive(changes, rebind))

    def missing_tool(manifest):
        del manifest['provenance']['game_data']['producer_sources'][port.RPK_TOOL]
    with pytest.raises(ValueError, match='archive producer binding mismatch'):
        port.verify_archive(case.rewrite_archive({}, missing_tool))

    def unbound_reader(manifest):
        manifest['provenance']['canonical_native_sources']['native/' + port.RPK_NATIVE] = '1' * 64
    with pytest.raises(ValueError, match='canonical native source binding mismatch: native/at1_installed_rpk.hpp'):
        port.verify_archive(case.rewrite_archive({}, unbound_reader))

    shutil.copyfile(data / rpk.COMPONENT_PATH, extracted / original_rpk)
    with pytest.raises(ValueError, match='unexpected component tree roster'):
        cd.validate_component_data_dir(extracted / 'game-data')
    (extracted / original_rpk).unlink()
    (extracted / first).write_bytes(b'!' + expected[first][1:])
    with pytest.raises(ValueError, match='do not reconstruct the retail archive digest'):
        cd.validate_component_data_dir(extracted / 'game-data')
