"""Native-label build/export provenance; actual AOT, invented Windows PE boundary."""
import json
import shutil
import sys
import zipfile

import pytest

import test_build_windows as bw
import test_package_port as ep
from test_native_build_inputs import source_export, args as source_args, rewrite_archive
from test_native_only_package import arguments, edit_archive
from test_native_slice_pipeline import composed, export_fixture, native_record, ROOT, R

build, port = bw.module, ep.port


@pytest.mark.parametrize('failure', ['missing', 'bytes', 'symlink', 'cmake', 'system-reference'])
def test_label_module_is_bound_even_with_aot_disabled(bw_fixture, failure):
    runtime = bw_fixture
    bw.stage_system_sources(runtime)
    ep.put(runtime, 'runtime/include/at1_battle_text.hpp', (ROOT/'native/at1_battle_text.hpp').read_bytes())
    for public, mirror in build.TEXTURE_LABEL_NATIVE_SOURCES.items():
        if public == mirror:
            continue
        target = runtime/mirror
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT/public, target)
    cmake = runtime/'CMakeLists.txt'
    cmake.write_text(cmake.read_text()+'\n'+'\n'.join(
        '${AT1_NATIVE_SOURCE_DIR}/'+public.split('/')[-1]
        for public,mirror in build.TEXTURE_LABEL_NATIVE_SOURCES.items() if public==mirror)+'\n')
    accepted = build.validate_native_sources(runtime)
    assert set(build.TEXTURE_LABEL_NATIVE_SOURCES) <= accepted.keys()
    target = runtime/'runtime/src/at1_texture_labels.cpp'
    if failure == 'bytes':
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((ROOT/'native/at1_texture_labels.cpp').read_bytes()+b'// drift\n')
    elif failure == 'cmake': cmake.write_text('${AT1_NATIVE_SOURCE_DIR}/at1_system_menu.cpp\n')
    elif failure == 'system-reference':
        # Shared headers still belong to the System consumer. Keep its valid UI
        # layout so only the added reference activates the missing label module.
        for public, mirror in build.TEXTURE_LABEL_NATIVE_SOURCES.items():
            path = runtime / mirror
            if public != mirror and path.name not in build.HOST_SUPPORT_HEADERS:
                path.unlink()
        cmake.write_text('${AT1_NATIVE_SOURCE_DIR}/at1_system_menu.cpp\n')
        assert 'native/at1_texture_labels.cpp' not in build.validate_native_sources(runtime)
        ep.put(runtime, 'runtime/src/system.cpp', '#include "at1_texture_labels.hpp"\n')
    elif failure == 'symlink':
        target.parent.mkdir(parents=True, exist_ok=True)
        target.symlink_to(ROOT/'native/at1_texture_labels.cpp')
    else:
        cmake.write_text(cmake.read_text().replace('${AT1_NATIVE_SOURCE_DIR}/at1_texture_labels.hpp', ''))
    with pytest.raises(ValueError, match='canonical|CMake|retired native runtime mirror'):
        build.validate_native_sources(runtime)


@pytest.fixture
def bw_fixture(tmp_path):
    # No Git/PE/compiler needed for the canonical mirror gate.
    return tmp_path


@pytest.mark.parametrize('failure', ['missing-producer', 'predecessor', 'script', 'module', 'source', 'raw', 'receipt'])
def test_actual_label_producer_refusals(composed, failure, tmp_path):
    _, _, stages, _ = composed
    runtime = tmp_path/'runtime'
    mappings = {**build.SLICE_NATIVE_SOURCES, **build.TEXTURE_LABEL_NATIVE_SOURCES,
                'native/at1_native_ui.hpp': 'runtime/include/at1_native_ui.hpp'}
    for public, mirror in mappings.items():
        if public != mirror:
            ep.put(runtime, mirror, (ROOT/public).read_bytes())
    for name in build.ADX_SOURCES: ep.put(runtime, name, (R/name).read_bytes())
    native = native_record(stages, labels=True, runtime=runtime)
    final = stages['texture_label']
    accepted = build.validate_texture_label_receipt(final, runtime, native)
    assert accepted['source_files'][build.TEXTURE_LABEL_PROFILE] == build.file_binding(ROOT/build.TEXTURE_LABEL_PROFILE)
    if failure == 'missing-producer': del native['texture_label_hooks']
    elif failure == 'predecessor': del native['name_text_hooks']
    elif failure == 'script': native['texture_label_hooks']['script']['sha256'] = '0'*64
    elif failure == 'module': native['texture_label_hooks']['staged_module_sources'].pop('runtime/include/at1_native_ui.hpp')
    elif failure == 'source': native['texture_label_hooks']['source_files']['tools/build_native_labels.py']['sha256'] = '0'*64
    elif failure == 'raw': native['texture_label_hooks']['raw_inputs']['generated_files'].pop('unit_0005.cpp')
    else: native['texture_label_hooks']['receipt']['sha256'] = '0'*64
    with pytest.raises(ValueError, match='texture-label'):
        build.validate_texture_label_receipt(final, runtime, native)


@pytest.mark.parametrize('member', [
    'native/at1_texture_labels.hpp', 'native/at1_texture_labels.cpp',
    'native/at1_battle_names.hpp', 'native/at1_battle_commands.hpp', 'native/at1_rodin_pc_font.hpp',
    'native/at1_caption_transport.hpp', 'native/at1_native_packets.hpp',
    *build.TEXTURE_LABEL_TOOLS,
])
def test_source_roster_and_rehashed_missing_member_refused(source_export, member):
    test = source_export
    port.export(source_args(test))
    with zipfile.ZipFile(test.destination) as archive:
        assert port.TEXTURE_LABEL_PACKAGE not in archive.namelist()
        assert 'upstream/runtime/runtime/src/at1_texture_labels.cpp' not in archive.namelist()
        for header in ('at1_battle_names.hpp','at1_battle_commands.hpp','at1_rodin_pc_font.hpp',
                       'at1_texture_labels.hpp','at1_caption_transport.hpp','at1_native_packets.hpp'):
            assert 'native/'+header in archive.namelist()
            assert 'upstream/runtime/runtime/include/'+header not in archive.namelist()
        manifest = json.loads(archive.read('package-manifest.json'))
        assert 'texture_label_hooks' not in manifest['provenance']  # staging is not enabled AOT
        assert manifest['provenance']['texture_label_source_files'] == build.texture_label_source_files(test.project)
    with pytest.raises(ValueError):
        port.verify_archive(rewrite_archive(test, {member: None}))


@pytest.mark.parametrize('catalog', [False, True])
def test_player_labels_are_optional_in_native_export(export_fixture, catalog):
    # The shared fixture already binds every real producer, including labels.
    test = export_fixture
    a = arguments(test)
    for (key, *_), path in zip(port.RU_PACKAGES, test.ru_inputs): setattr(a, key, path)
    # Packaging treats this opaque fixture as bytes; compiler/runtime semantic
    # admission is tested by the caption owner, not certified by this exporter.
    if catalog: a.native_labels_package = ep.put(test.root, 'label input/menu.at1labels', b'AT1LBL2\0'+bytes(72))
    result = port.export(a)
    assert result['membership_crc_sha256_verified']
    with zipfile.ZipFile(test.destination) as archive:
        manifest = json.loads(archive.read('package-manifest.json'))
        assert (port.TEXTURE_LABEL_PACKAGE in manifest['files']) is catalog
        assert 'texture_label_hooks' in manifest['provenance']
        assert ('native_labels_package' in manifest['provenance']) is catalog
    mutations = [('producer', lambda m: m['provenance'].pop('texture_label_hooks')),
                 ('predecessor', lambda m: m['provenance'].pop('name_text_hooks')),
                 ('sources', lambda m: m['provenance'].pop('texture_label_source_files')),
                 ('module', lambda m: m['provenance']['texture_label_hooks']['staged_module_sources'].clear())]
    for _, mutate in mutations:
        with pytest.raises(ValueError, match='texture-label|native labels|native producer provenance mismatch: (name_text|texture_label)'):
            port.verify_archive(edit_archive(test, edit_manifest=mutate))
    receipt = 'diagnostics/build/'+build.TEXTURE_LABEL_RECEIPT
    with pytest.raises(ValueError): port.verify_archive(edit_archive(test, {receipt: None}))
    if catalog:
        for mutation in ('missing', 'tampered', 'dropped-provenance', 'wrong-producer'):
            changes, mutate = {}, None
            if mutation == 'missing': changes[port.TEXTURE_LABEL_PACKAGE] = None
            elif mutation == 'tampered': changes[port.TEXTURE_LABEL_PACKAGE] = b'AT1LBL2\0'+bytes(73)
            elif mutation == 'dropped-provenance': mutate = lambda m: m['provenance'].pop('native_labels_package')
            else: mutate = lambda m: m['provenance']['native_labels_package']['producer'].update(sha256='0'*64)
            with pytest.raises(ValueError, match='native labels|inventory'):
                port.verify_archive(edit_archive(test, changes, mutate))


@pytest.mark.parametrize('failure', ['missing', 'directory', 'symlink', 'magic', 'short', 'oversize'])
def test_compiled_catalog_file_boundary(tmp_path, failure):
    path = tmp_path/'menu.at1labels'
    path.write_bytes(b'AT1LBL2\0'+bytes(72))
    assert port.native_labels_package(path) == path
    if failure == 'missing': path.unlink()
    elif failure == 'directory': path.unlink(); path.mkdir()
    elif failure == 'symlink':
        source = tmp_path/'real.at1labels'
        path.rename(source); path.symlink_to(source)
    elif failure == 'magic': path.write_bytes(b'FOREIGN\0'+bytes(68))
    elif failure == 'short': path.write_bytes(b'AT1LBL2\0')
    else: path.write_bytes(b'AT1LBL2\0'+bytes(16 << 20))
    with pytest.raises(ValueError, match='native labels package'):
        port.native_labels_package(path)


def test_embedded_v2_atlas_does_not_inherit_v1_size_limit(tmp_path):
    path = tmp_path/'menu.at1labels'
    body = bytes(64 << 10)
    path.write_bytes(b'AT1LBL2\0'+body)
    assert port.native_labels_package(path) == path
    path.write_bytes(b'AT1LBL1\0'+body)
    with pytest.raises(ValueError, match='size bound'): port.native_labels_package(path)


@pytest.mark.parametrize('player,ru', [(False, False), (True, False), (True, True)])
def test_optional_catalog_requires_ru_and_enabled_producer(export_fixture, player, ru):
    test = export_fixture
    a = arguments(test, player)
    a.native_labels_package = ep.put(test.root, 'menu.at1labels', b'AT1LBL1\0'+bytes(68))
    if ru:
        for (key, *_), path in zip(port.RU_PACKAGES, test.ru_inputs): setattr(a, key, path)
    if player and ru:
        del test.native_receipt['texture_label_hooks']
        ep.json_put(test.nb, 'build-receipt.json', test.native_receipt)
    expected = ('native PC profile requires producer: texture_label' if player and ru else
                '--native-labels-package is PLAYER-only and requires both RU packages')
    with pytest.raises(ValueError) as error:
        port.prepare(a)
    assert str(error.value) == expected
    assert not test.destination.exists()
