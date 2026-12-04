"""Optional native labels in an exported player archive."""
import hashlib
import json
import struct
import zipfile
import zlib

import pytest

import test_build_windows as bw
import test_package_port as ep
from test_native_only_package import fixture as label_export, arguments, edit_archive

ROOT = ep.PROJECT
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


@pytest.mark.parametrize('catalog', [False, True])
def test_player_labels_are_optional_in_native_export(label_export, catalog):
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
        notice = archive.read(port.CAPTION_RASTERIZER_NOTICE)
        assert notice == port.caption_rasterizer_notice((test.project/port.CAPTION_RASTERIZER_HEADER).read_bytes())
        if catalog:
            assert archive.read(port.TEXTURE_LABEL_PACKAGE) == payload
            assert manifest['provenance']['native_labels_package']['format'] == 'at1-native-label-package-v3'
    if catalog:
        for member in (port.TEXTURE_LABEL_PACKAGE, port.TEXTURE_LABEL_PLAYER_LICENSE, port.CAPTION_RASTERIZER_NOTICE):
            with pytest.raises(ValueError):
                port.verify_archive(edit_archive(test, {member: None}))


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


@pytest.mark.parametrize('player', [False, True])
def test_catalog_requires_player_with_ru_packages(label_export, player):
    args = arguments(label_export, player)
    args.native_labels_package = ep.put(label_export.root, 'menu.at1labels', V3_CATALOG_ENVELOPE)
    with pytest.raises(ValueError, match='requires both RU packages'):
        port.export(args)
    assert not label_export.destination.exists()
