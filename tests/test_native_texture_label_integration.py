"""Native-label build/export provenance; actual AOT, invented Windows PE boundary."""
import hashlib
import json
import struct
import zipfile
import zlib

import pytest

import test_build_windows as bw
import test_package_port as ep
from native_header_delivery import source_export as delivered_sources
from test_native_build_inputs import source_export, args as source_args, rewrite_archive
from test_native_only_package import arguments, edit_archive
from test_native_slice_pipeline import composed, export_baseline, export_fixture, native_record, ROOT, R

build, port = bw.module, ep.port
V3_CATALOG_ENVELOPE = b'AT1LBL3\0'+bytes(76)


def caption_catalog(project):
    profile = (project/build.TEXTURE_LABEL_PROFILE).read_bytes()
    binding = json.loads(profile)
    source = binding['labels'][0]
    font = (project/'localization/ru-opening/typeface/DaysOne-Regular.ttf').read_bytes()
    text = 'Тест'.encode()
    preamble = struct.pack('<8s32s32sII', b'AT1LBL3\0', bytes.fromhex(binding['elf_sha256']),
                           hashlib.sha256(profile).digest(), 1, len(font))
    row = struct.pack('<III6iI', 1, 0, int(source['sprite'], 16), 19, 19, 0, 0, *source['size'], len(text))
    payload = preamble+font+row+text
    return payload+struct.pack('<I', zlib.crc32(payload))


@pytest.fixture
def bw_fixture(tmp_path):
    # No Git/PE/compiler needed for the canonical mirror gate.
    return tmp_path


@pytest.mark.parametrize('failure', ['missing-producer', 'predecessor', 'script', 'module', 'source', 'raw', 'receipt'])
def test_actual_label_producer_refusals(composed, failure):
    _, _, stages, _ = composed
    # The real producer validates its complete dependency closure before a
    # deliberately corrupted receipt reaches the label-specific refusal.
    runtime = delivered_sources()/'upstream/runtime'
    native = native_record(stages, labels=True, runtime=runtime)
    final = stages['screen']
    accepted = build.validate_texture_label_receipt(final, runtime, native)
    assert accepted['source_files'][build.TEXTURE_LABEL_PROFILE] == build.file_binding(ROOT/build.TEXTURE_LABEL_PROFILE)
    if failure == 'missing-producer': del native['texture_label_hooks']
    elif failure == 'predecessor': del native['name_text_hooks']
    elif failure == 'script': native['texture_label_hooks']['script']['sha256'] = '0'*64
    elif failure == 'module': native['texture_label_hooks']['staged_module_sources'].pop('native/at1_native_ui.hpp')
    elif failure == 'source': native['texture_label_hooks']['source_files']['tools/build_native_labels.py']['sha256'] = '0'*64
    elif failure == 'raw': native['texture_label_hooks']['raw_inputs']['generated_files'].pop('unit_0005.cpp')
    else: native['texture_label_hooks']['receipt']['sha256'] = '0'*64
    with pytest.raises(ValueError, match='texture-label'):
        build.validate_texture_label_receipt(final, runtime, native)


@pytest.mark.parametrize('member', [
    'native/at1_texture_labels.hpp', 'native/at1_texture_labels.cpp',
    'native/at1_battle_names.hpp', 'native/at1_battle_commands.hpp', 'native/at1_pc_caption_font.hpp',
    'native/stb_truetype.h',
    *build.TEXTURE_LABEL_TOOLS,
])
def test_source_roster_and_rehashed_missing_member_refused(source_export, member):
    test = source_export
    port.export(source_args(test))
    with zipfile.ZipFile(test.destination) as archive:
        assert port.TEXTURE_LABEL_PACKAGE not in archive.namelist()
        for header in ('at1_battle_names.hpp','at1_battle_commands.hpp','at1_pc_caption_font.hpp',
                       'at1_texture_labels.hpp'):
            assert 'native/'+header in archive.namelist()
        manifest = json.loads(archive.read('package-manifest.json'))
        assert 'texture_label_hooks' not in manifest['provenance']  # staging is not enabled AOT
        assert manifest['provenance']['texture_label_source_files'] == build.texture_label_source_files(test.project)
    with pytest.raises(ValueError):
        port.verify_archive(rewrite_archive(test, {member: None}))


@pytest.fixture
def label_export(export_fixture, tmp_path, monkeypatch):
    # The built tree is reusable; each publication/refusal owns its destination.
    monkeypatch.setattr(export_fixture, 'destination', tmp_path/'player.zip')
    return export_fixture


@pytest.mark.parametrize('catalog', [False, True])
def test_player_labels_are_optional_in_native_export(label_export, catalog):
    # The shared fixture already binds every real producer, including labels.
    test = label_export
    a = arguments(test)
    for (key, *_), path in zip(port.RU_PACKAGES, test.ru_inputs): setattr(a, key, path)
    payload = caption_catalog(test.project) if catalog else b''
    if catalog: a.native_labels_package = ep.put(test.root, 'label input/menu.at1labels', payload)
    result = port.export(a)
    assert result['membership_crc_sha256_verified']
    with zipfile.ZipFile(test.destination) as archive:
        manifest = json.loads(archive.read('package-manifest.json'))
        assert (port.TEXTURE_LABEL_PACKAGE in manifest['files']) is catalog
        assert (port.TEXTURE_LABEL_PLAYER_LICENSE in manifest['files']) is catalog
        assert 'texture_label_hooks' in manifest['provenance']
        assert ('native_labels_package' in manifest['provenance']) is catalog
        notice = archive.read(port.CAPTION_RASTERIZER_NOTICE)
        header = (test.project/port.CAPTION_RASTERIZER_HEADER).read_bytes()
        assert notice == port.caption_rasterizer_notice(header)
        assert manifest['provenance']['caption_rasterizer_notice'] == {
            'source_sha256': manifest['provenance']['canonical_native_sources'][port.CAPTION_RASTERIZER_HEADER],
            'file': manifest['files'][port.CAPTION_RASTERIZER_NOTICE]}
        if catalog:
            assert archive.read(port.TEXTURE_LABEL_PACKAGE) == payload
            assert manifest['provenance']['native_labels_package']['format'] == 'at1-native-label-package-v3'
    mutations = [('producer', lambda m: m['provenance'].pop('texture_label_hooks')),
                 ('predecessor', lambda m: m['provenance'].pop('name_text_hooks')),
                 ('sources', lambda m: m['provenance'].pop('texture_label_source_files')),
                 ('module', lambda m: m['provenance']['texture_label_hooks']['staged_module_sources'].clear())]
    for _, mutate in mutations:
        with pytest.raises(ValueError, match='texture-label|native labels|native producer provenance mismatch: (name_text|texture_label)'):
            port.verify_archive(edit_archive(test, edit_manifest=mutate))
    receipt = 'diagnostics/build/'+build.TEXTURE_LABEL_RECEIPT
    with pytest.raises(ValueError): port.verify_archive(edit_archive(test, {receipt: None}))
    with pytest.raises(ValueError, match='stb_truetype license archive source/payload inventory mismatch'):
        port.verify_archive(edit_archive(test, {port.CAPTION_RASTERIZER_NOTICE: None}))

    def rebind_rasterizer_file(manifest):
        manifest['provenance']['caption_rasterizer_notice']['file'] = manifest['files'][port.CAPTION_RASTERIZER_NOTICE]

    with pytest.raises(ValueError, match='stb_truetype license archive source/payload inventory mismatch'):
        port.verify_archive(edit_archive(test, {port.CAPTION_RASTERIZER_NOTICE: notice+b'\n'}, rebind_rasterizer_file))
    if catalog:
        for mutation in ('missing', 'tampered', 'missing-license', 'dropped-provenance', 'wrong-producer'):
            changes, mutate = {}, None
            if mutation == 'missing': changes[port.TEXTURE_LABEL_PACKAGE] = None
            elif mutation == 'tampered': changes[port.TEXTURE_LABEL_PACKAGE] = payload+b'\0'
            elif mutation == 'missing-license': changes[port.TEXTURE_LABEL_PLAYER_LICENSE] = None
            elif mutation == 'dropped-provenance': mutate = lambda m: m['provenance'].pop('native_labels_package')
            else: mutate = lambda m: m['provenance']['native_labels_package']['producer'].update(sha256='0'*64)
            with pytest.raises(ValueError, match='native labels|inventory'):
                port.verify_archive(edit_archive(test, changes, mutate))

        def rebind_catalog_file(manifest):
            manifest['provenance']['native_labels_package']['file'] = manifest['files'][port.TEXTURE_LABEL_PACKAGE]

        for content, rejection in (
            (b'AT1LBL1\0'+V3_CATALOG_ENVELOPE[8:], 'magic mismatch'),
            (b'AT1LBL2\0'+V3_CATALOG_ENVELOPE[8:], 'magic mismatch'),
            (V3_CATALOG_ENVELOPE[:-1], 'size bound'),
            (b'AT1LBL3\0'+bytes((512 << 10)-7), 'size bound'),
        ):
            with pytest.raises(ValueError, match='native labels package '+rejection):
                port.verify_archive(edit_archive(test, {port.TEXTURE_LABEL_PACKAGE: content}, rebind_catalog_file))

        def use_legacy_receipt(manifest):
            manifest['provenance']['native_labels_package']['format'] = 'at1-native-label-package-v1'

        with pytest.raises(ValueError, match='native labels package archive source/payload inventory mismatch'):
            port.verify_archive(edit_archive(test, edit_manifest=use_legacy_receipt))


@pytest.mark.parametrize('failure', ['missing', 'directory', 'symlink', 'magic', 'v1', 'v2', 'short', 'oversize'])
def test_compiled_catalog_file_boundary(tmp_path, failure):
    path = tmp_path/'menu.at1labels'
    path.write_bytes(V3_CATALOG_ENVELOPE)
    assert port.native_labels_package(path) == path
    if failure == 'missing': path.unlink()
    elif failure == 'directory': path.unlink(); path.mkdir()
    elif failure == 'symlink':
        source = tmp_path/'real.at1labels'
        path.rename(source); path.symlink_to(source)
    elif failure == 'magic': path.write_bytes(b'FOREIGN\0'+V3_CATALOG_ENVELOPE[8:])
    elif failure == 'v1': path.write_bytes(b'AT1LBL1\0'+V3_CATALOG_ENVELOPE[8:])
    elif failure == 'v2': path.write_bytes(b'AT1LBL2\0'+V3_CATALOG_ENVELOPE[8:])
    elif failure == 'short': path.write_bytes(V3_CATALOG_ENVELOPE[:-1])
    else: path.write_bytes(b'AT1LBL3\0'+bytes((512 << 10)-7))
    with pytest.raises(ValueError, match='native labels package'):
        port.native_labels_package(path)


def test_v3_catalog_accepts_inclusive_size_ceiling(tmp_path):
    path = tmp_path/'menu.at1labels'
    path.write_bytes(b'AT1LBL3\0'+bytes((512 << 10)-8))
    assert port.native_labels_package(path) == path


def test_caption_rasterizer_projects_pinned_upstream_license():
    header = (ROOT/port.CAPTION_RASTERIZER_HEADER).read_bytes().replace(b'\r\n', b'\n')
    notice = port.caption_rasterizer_notice(header)
    assert b'ALTERNATIVE A - MIT License' in notice and b'ALTERNATIVE B - Public Domain' in notice
    assert port.caption_rasterizer_notice(header.replace(b'\n', b'\r\n')) == notice
    with pytest.raises(ValueError, match='stb_truetype license content mismatch'):
        port.caption_rasterizer_notice(header.replace(b'Copyright (c) 2017 Sean Barrett', b'Copyright erased'))


@pytest.mark.parametrize('player,ru', [(False, False), (True, False), (True, True)])
def test_optional_catalog_requires_ru_and_enabled_producer(label_export, player, ru):
    test = label_export
    a = arguments(test, player)
    a.native_labels_package = ep.put(test.root, 'menu.at1labels', V3_CATALOG_ENVELOPE)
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
