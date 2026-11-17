"""Native game-data PLAYER export seam; invented data/PE/Git, never a game."""
from __future__ import annotations
import configparser
import json
from pathlib import Path
import unittest
import zipfile
import test_package_port as base

port = base.port


class GameDataPackageTests(unittest.TestCase):
    # Reuse the canonical export fixture without inheriting unrelated test cases.
    git = base.ExportTests.git
    bind_source = base.ExportTests.bind_source
    call = base.ExportTests.call
    rewrite_archive = base.ExportTests.rewrite_archive

    def setUp(self):
        base.ExportTests.setUp(self)
        self.data = self.root / 'imported game data'
        self.data.mkdir()
        base.put(self.data, 'boot.elf', b'\x7fELF invented original input, not a game')
        base.put(self.data, 'disc.at1pak', b'AT1PAK01' + b'invented sparse content')
        self.refresh_manifest()
        elf = port.digest(self.data / 'boot.elf')
        self.native_receipt['elf_sha256'] = elf
        self.launcher_receipt['accepted_elf_sha256'] = elf
        base.json_put(self.nb, 'build-receipt.json', self.native_receipt)
        base.json_put(self.lb, 'launcher-build.json', self.launcher_receipt)
        # Invented producer used only by this fixture. Real importer/native reader
        # admission is tested separately; no production ELF guard is weakened.
        base.put(self.project, 'tools/build_game_data.py', '''import hashlib, json
from pathlib import Path
def validate_game_data_dir(root):
    root=Path(root)
    records=json.loads((root/'manifest.json').read_text())['files']
    rows=[]
    for name in ('boot.elf','disc.at1pak','manifest.json'):
        data=(root/name).read_bytes()
        row={'path':name,'size':len(data),'sha256':hashlib.sha256(data).hexdigest()}
        if name!='manifest.json' and records[name]!={'size':row['size'],'sha256':row['sha256']}:
            raise ValueError('fixture producer content mismatch')
        rows.append(row)
    return {'schema':1,'logical_bytes':4096,'files':rows}
''')
        base.put(self.project, 'tools/at1_pak.py', '# invented PAK reader\n')
        for name in port.GAME_DATA_NATIVE_FILES:
            source = 'native/' + name
            value = b'invented native data source ' + name.encode()
            base.put(self.project, source, value)
            base.put(self.runtime, port.runtime_native_path(name), value)
        for name in ('host/game_data_boot.hpp', 'runtime/src/disc.cpp', 'runtime/include/ps2/disc.hpp'):
            base.put(self.runtime, name, b'invented linked data consumer ' + name.encode())
        with (self.runtime / 'CMakeLists.txt').open('a') as stream:
            stream.write('add_library(data runtime/src/at1_game_data_pak.cpp)\n')
        self.native_receipt['canonical_native_sources'] = {
            'native/' + name: port.digest(self.project / ('native/' + name)) for name in port.GAME_DATA_NATIVE_FILES}
        base.ExportTests.rebind_runtime_receipt(self)

    def refresh_manifest(self):
        base.json_put(self.data, 'manifest.json', {
            'files': {name: port.binding(self.data / name) for name in ('boot.elf', 'disc.at1pak')}})

    def export_data(self, *extra, **kwargs):
        return self.call('--game-data', str(self.data), *extra, **kwargs)

    def test_game_data_real_export_exact_payload_and_portable_defaults(self):
        base.put(self.data, 'private-card.ps2', b'never copy unrelated files')
        result = self.export_data()
        self.assertTrue(result['membership_crc_sha256_verified'])
        self.assertFalse(result['game_launched'])
        with zipfile.ZipFile(self.destination) as archive:
            names = {n for n in archive.namelist() if n.startswith('game-data/')}
            self.assertEqual(names, {'game-data/' + n for n in port.GAME_DATA_FILES})
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['provenance']['game_data']['logical_bytes'], 4096)
            for name in names:
                self.assertEqual(manifest['provenance']['game_data']['files'][name], manifest['files'][name])
            cfg = configparser.ConfigParser()
            cfg.read_string(archive.read('config/launcher-defaults.ini').decode())
            self.assertEqual(cfg['launcher']['iso'], '')
            self.assertIn(b'runs without an external ISO', archive.read('NOTICES.md'))
        self.assertEqual(port.verify_archive(self.destination)['kind'], 'player')

    def test_game_data_source_and_reference_backend_refused(self):
        for extra, source in [((), True), (('--renderer', 'pcsx2'), False),
                              (('--iso', 'C:\\not-opened.iso'), False)]:
            with self.subTest(extra=extra, source=source):
                result = self.export_data(*extra, source=source, success=False)
                self.assertIn('--game-data', result['error'])
                self.assertFalse(self.destination.exists())

    def test_game_data_wrong_boot_source_refused(self):
        base.put(self.data, 'boot.elf', b'\x7fELF wrong source')
        self.refresh_manifest()
        result = self.export_data(success=False)
        self.assertIn('boot ELF/runtime source mismatch', result['error'])
        self.assertFalse(self.destination.exists())

    def test_game_data_wrong_magic_even_with_rehashed_manifest_refused(self):
        base.put(self.data, 'disc.at1pak', b'WRONG001' + b'invented content')
        self.refresh_manifest()
        result = self.export_data(success=False)
        self.assertIn('disc magic mismatch', result['error'])

    def test_game_data_missing_member_even_if_inventory_rewritten_refused(self):
        self.export_data()
        rewritten = self.rewrite_archive({'game-data/disc.at1pak': None},
            lambda manifest: manifest['provenance']['game_data']['files'].pop('game-data/disc.at1pak'))
        with self.assertRaisesRegex(ValueError, 'game-data archive inventory mismatch'):
            port.verify_archive(rewritten)

    def test_game_data_stripped_provenance_refused(self):
        self.export_data()
        rewritten = self.rewrite_archive({}, lambda manifest: manifest['provenance'].pop('game_data'))
        with self.assertRaisesRegex(ValueError, 'game-data archive inventory mismatch'):
            port.verify_archive(rewritten)

    def test_historical_v1_pak_provenance_still_verifies(self):
        self.export_data()

        def historical(manifest):
            record = manifest['provenance']['game_data']
            record['format'] = 'at1-native-game-data-v1'
            record.pop('producer_reader')

        self.assertTrue(port.verify_archive(self.rewrite_archive({}, historical))['membership_crc_sha256_verified'])

    def test_game_data_payload_source_drift_refused(self):
        with (self.data / 'disc.at1pak').open('ab') as stream:
            stream.write(b'changed after import')
        result = self.export_data(success=False)
        self.assertIn('producer content mismatch', result['error'])
        self.assertFalse(self.destination.exists())

    def test_game_data_destination_inside_input_refused(self):
        self.destination = self.data / 'must-not-create.zip'
        result = self.export_data(success=False)
        self.assertIn('outside input trees', result['error'])
        self.assertFalse(self.destination.exists())

    def test_game_data_injected_into_source_archive_refused(self):
        self.call(source=True)
        for name in ('native/original-data.at1pak', 'native/disc.at1layout'):
            with self.subTest(name=name):
                rewritten = self.rewrite_archive({name: b'invented disc content'})
                with self.assertRaisesRegex(ValueError, 'non-source archive member'):
                    port.verify_archive(rewritten)
