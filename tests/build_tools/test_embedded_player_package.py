"""The embedded Windows producer publishes one root game executable."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import zipfile

import pytest
import test_package_port as package_fixture
from test_native_only_package import arguments, fixture  # noqa: F401


port = package_fixture.port


def test_embedded_player_single_exe_roundtrip_and_rehashed_extra_exe_refused(fixture):
    args = arguments(fixture)
    result = port.export(args)
    assert result['provenance']['entrypoint'] == port.EMBEDDED_PLAYER_ENTRY
    assert set(result['provenance']['producer_receipts']) == {'runtime'}
    with zipfile.ZipFile(args.destination) as archive:
        assert {name for name in archive.namelist() if name.lower().endswith('.exe')} == {'ArTonelico.exe'}
        assert archive.read('ArTonelico.exe') == (fixture.nb / 'ArTonelico.exe').read_bytes()
    assert port.verify_archive(args.destination)['membership_crc_sha256_verified']
    changed = fixture.rewrite_archive({'ArTonelicoLauncher.exe': b'legacy duplicate'})
    with pytest.raises(ValueError, match='embedded Windows startup archive inventory mismatch'):
        port.verify_archive(changed)


def test_embedded_player_refuses_missing_build_proof_or_second_launcher(fixture):
    args = arguments(fixture)
    args.launcher_build = fixture.root / 'retired-launcher-build'
    with pytest.raises(ValueError, match='retired external GS/sidecar'):
        port.export(args)
    args.launcher_build = None
    fixture.native_receipt.pop('entrypoint')
    package_fixture.json_put(fixture.nb, 'build-receipt.json', fixture.native_receipt)
    with pytest.raises(ValueError, match='embedded Windows startup receipt'):
        port.export(args)
    assert not args.destination.exists()
