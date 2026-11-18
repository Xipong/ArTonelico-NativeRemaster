"""Bundled HD placeholders exercise portable defaults and manifest binding."""
import configparser
import hashlib
import json
import struct
import zipfile

import pytest
import test_package_port as fixtures


port = fixtures.port


@pytest.fixture
def bundled_art():
    case = fixtures.ExportTests()
    case.setUp()
    try:
        case.hd_sources()
        case.native_receipt['elf_sha256'] = port.RESOURCE_ELF_SHA
        case.launcher_receipt['accepted_elf_sha256'] = port.RESOURCE_ELF_SHA
        fixtures.json_put(case.nb, 'build-receipt.json', case.native_receipt)
        fixtures.json_put(case.lb, 'launcher-build.json', case.launcher_receipt)
        art = case.root / 'custom art'
        key = '1234-00000000'
        member = f'replacements/{key}.dds'
        dds = bytearray(144)
        dds[:4] = b'DDS '
        struct.pack_into('<7I', dds, 4, 124, 0x81007, 4, 4, 16, 0, 0)
        struct.pack_into('<II4s', dds, 76, 32, 4, b'DXT5')
        struct.pack_into('<I', dds, 108, 0x1000)
        fixtures.put(art, member, dds)
        fixtures.json_put(art, 'manifest.json', {'format': port.BUNDLED_ART_FORMAT, 'entries': [
            {'key': key, 'path': member, 'size': [4, 4], 'sha256': hashlib.sha256(dds).hexdigest()},
        ]})
        fixtures.put(art, 'README.md', 'Sidecar-only notes')
        yield case, art, member
    finally:
        case.doCleanups()


def test_bundle_uses_relative_texture_root_and_verifies_manifest(bundled_art):
    case, art, member = bundled_art
    result = case.call('--bundled-art', str(art))
    assert result['status'] == 'exported'
    target = port.BUNDLED_ART_DIR + '/' + member
    with zipfile.ZipFile(case.destination) as archive:
        cfg = configparser.ConfigParser()
        cfg.read_string(archive.read('config/launcher-defaults.ini').decode())
        assert cfg['launcher']['textures'] == port.BUNDLED_ART_DIR
        assert cfg['launcher']['renderer'] == 'native'
        assert {n for n in archive.namelist() if n.startswith('HD-Art/')} == {target, port.BUNDLED_ART_MANIFEST}
        assert archive.read(target) == (art / member).read_bytes()
        provenance = json.loads(archive.read('package-manifest.json'))['provenance']
        assert provenance['bundled_art']['files'][target] == port.binding(art / member)
    assert port.verify_archive(case.destination)['membership_crc_sha256_verified']

    wrong = bytearray((art / member).read_bytes())
    wrong[-1] = 1

    def edit_manifest(manifest):
        manifest['provenance']['bundled_art']['files'][target] = manifest['files'][target]

    modified = case.rewrite_archive({target: wrong}, edit_manifest)
    with pytest.raises(ValueError, match='bundled HD art archive content/receipt drift'):
        port.verify_archive(modified)


def test_bundle_refuses_external_override_and_undeclared_dds(bundled_art):
    case, art, member = bundled_art
    refusal = case.call('--bundled-art', str(art), '--textures', 'another-pack', success=False)
    assert 'without --textures override' in refusal['error']
    refusal = case.call('--bundled-art', str(art), source=True, success=False)
    assert 'PLAYER-only' in refusal['error']
    fixtures.put(art, 'replacements/abab-00000000.dds', (art / member).read_bytes())
    refusal = case.call('--bundled-art', str(art), success=False)
    assert 'replacement inventory mismatch' in refusal['error']
    assert not case.destination.exists()
