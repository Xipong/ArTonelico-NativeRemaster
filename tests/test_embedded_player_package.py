"""The embedded Windows producer publishes one root game executable."""
import zipfile

import pytest
import test_package_port as legacy
from test_native_only_package import arguments, fixture  # noqa: F401


port = legacy.port


def prepare_embedded(case):
    entrypoint = dict(port.EMBEDDED_PLAYER_ENTRY)
    sources = {name: ('// disc.at1layout' if name == 'native/port_launcher.cpp' else '// fixture') for name in port.EMBEDDED_ENTRY_SOURCES}
    for name, text in sources.items():
        legacy.put(case.project, name, text)
    case.native_receipt.update(entrypoint=entrypoint, entrypoint_source_files={name: port.digest(case.project / name) for name in sources},
                               entrypoint_game_data={'magic': 'AT1LAY01', 'requires': ['boot.elf', 'disc.at1layout']},
                               elf_sha256=port.RESOURCE_ELF_SHA)
    legacy.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    args = arguments(case)
    return args


def test_embedded_player_single_exe_roundtrip_and_rehashed_extra_exe_refused(fixture):
    args = prepare_embedded(fixture)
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
    args.launcher_build = fixture.lb
    with pytest.raises(ValueError, match='retired external GS/sidecar'):
        port.export(args)
    args.launcher_build = None
    fixture.native_receipt.pop('entrypoint')
    legacy.json_put(fixture.nb, 'build-receipt.json', fixture.native_receipt)
    with pytest.raises(ValueError, match='embedded Windows startup receipt'):
        port.export(args)
    assert not args.destination.exists()
