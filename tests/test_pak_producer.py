"""Previously supported AT1PAK PLAYER provenance is no longer admitted."""
import pytest
from test_game_data_package import package_case, port


@pytest.mark.parametrize('schema', [1, 2])
def test_legacy_player_archive_provenance_is_refused(package_case, schema):
    case = package_case
    case.call()
    boot = 'game-data/boot.elf'
    pack = 'game-data/disc.at1pak'
    payload = {boot: b'\x7fELF invented', pack: b'AT1PAK01 invented', 'game-data/manifest.json': b'{}'}

    def legacy(manifest):
        files = manifest['files']
        provenance = manifest['provenance']
        provenance['accepted_elf_sha256'] = files[boot]['sha256']
        record = {'format': f'at1-native-game-data-v{schema}', 'logical_bytes': 4096,
                  'files': {name: files[name] for name in payload},
                  'producer_script': {'size': 123, 'sha256': 'a' * 64}}
        if schema == 2:
            record['producer_reader'] = {'size': 456, 'sha256': 'b' * 64}
        provenance['game_data'] = record

    with pytest.raises(ValueError, match='retired game-data archive format'):
        port.verify_archive(case.rewrite_archive(payload, legacy))
