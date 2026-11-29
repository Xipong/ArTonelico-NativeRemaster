"""Portable exports reject embedded texture packs while keeping explicit paths."""

import configparser
from pathlib import Path
import sys
import zipfile

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import test_package_port as fixtures


@pytest.fixture(scope='module')
def distribution():
    case = fixtures.ExportTests()
    case.setUp()
    try:
        result = case.call()
        assert result['status'] == 'exported'
        yield case
    finally:
        case.doCleanups()


def test_default_keeps_original_textures_and_retires_publisher_option(distribution):
    with zipfile.ZipFile(distribution.destination) as archive:
        cfg = configparser.ConfigParser()
        cfg.read_string(archive.read('config/launcher-defaults.ini').decode())
        assert cfg['launcher']['textures'] == ''
        assert cfg['launcher']['language'] == 'japanese'
    assert fixtures.port.verify_archive(distribution.destination)['membership_crc_sha256_verified']
    with pytest.raises(SystemExit) as error:
        fixtures.port.parser().parse_args(['--player', '--bundled-art', 'old-pack'])
    assert error.value.code == 2


@pytest.mark.parametrize('member,error', [
    ('hD-aRt/manifest.json', 'retired bundled HD-Art archive content'),
    ('custom/replacements/1234-00000000.DDS', 'archive DDS must be in'),
    ('localization/ru-opening/textures/1234-00000000.dds', 'texture localization archive provenance'),
])
def test_verify_rejects_embedded_replacements_even_if_rehashed(distribution, member, error):
    archive = distribution.rewrite_archive({member: b'test content'})
    with pytest.raises(ValueError, match=error):
        fixtures.port.verify_archive(archive)


def test_verify_rejects_old_bundle_provenance_without_payload(distribution):
    def mark_bundled(manifest):
        manifest['provenance']['bundled_art'] = {}

    archive = distribution.rewrite_archive({}, mark_bundled)
    with pytest.raises(ValueError, match='retired bundled HD-Art archive content'):
        fixtures.port.verify_archive(archive)
