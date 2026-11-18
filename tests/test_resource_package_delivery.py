"""Synthetic archive-closure regression tests; no retail assets or game build."""
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import package_port as package
import resource_profile as profile

class Archive:
    def __init__(self, files=None): self.files = files or {}
    def read(self, name): return self.files[name]

class PackageDeliveryTests(unittest.TestCase):
    def manifest(self, kind='player'):
        return {'kind': kind, 'provenance': {
            'runtime_source': {'modified_files': {}},
            'canonical_native_sources': {}, 'native_slices': {}}}

    def roster(self, manifest, files=None):
        archive = Archive(files)
        return package.archive_slice_native_files(archive, manifest, set(archive.files))

    def test_historical_player_and_source_need_no_new_translation_unit(self):
        self.assertNotIn('at1_resource_package.cpp', self.roster(self.manifest()))
        files = {'upstream/runtime/runtime/src/at1_native_resources.cpp':
                 b'bool Package::load(std::span<const std::uint8_t> b) {}'}
        self.assertNotIn('at1_resource_package.cpp', self.roster(self.manifest('source'), files))

    def test_each_retained_player_record_requires_missing_implementation(self):
        public = 'native/at1_resource_package.cpp'
        staged = 'runtime/src/at1_resource_package.cpp'
        for evidence in ('canonical', 'runtime', 'hook', 'receipt'):
            with self.subTest(evidence=evidence):
                m = self.manifest(); p = m['provenance']; files = {}
                if evidence == 'canonical': p['canonical_native_sources'][public] = 'a' * 64
                if evidence == 'runtime': p['runtime_source']['modified_files'][staged] = 'a' * 64
                if evidence == 'hook': p['native_slices']['resource'] = {'adapter_sources': {public: 'a' * 64}}
                if evidence == 'receipt': files['diagnostics/build/' + package.SLICE_RECEIPTS['resource']] = json.dumps({'adapter_sources': {public: 'a' * 64}}).encode()
                self.assertIn('at1_resource_package.cpp', self.roster(m, files))

    def test_source_consumer_keeps_requirement_after_metadata_removal(self):
        for path, content in (
            ('upstream/runtime/CMakeLists.txt', b'runtime/src/at1_resource_package.cpp'),
            ('upstream/runtime/runtime/src/at1_native_resources.cpp', b'bool Session::configure() {}'),
            ('upstream/runtime/runtime/src/at1_resource_package.cpp', b'bool Package::load() {}')):
            with self.subTest(path=path):
                self.assertIn('at1_resource_package.cpp', self.roster(self.manifest('source'), {path: content}))

    def test_producer_historical_and_missing_split_file(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d); (root / 'native').mkdir()
            owner = root / 'native/at1_native_resources.cpp'
            owner.write_text('bool Package::load() {}')
            self.assertNotIn('native/at1_resource_package.cpp', profile.build_inputs(root))
            owner.write_text('bool Session::configure() {}')
            self.assertIn('native/at1_resource_package.cpp', profile.build_inputs(root))
            owner.write_text('bool Package::load() {}')
            (root / 'native/at1_resource_package.cpp').write_text('// split implementation')
            self.assertIn('native/at1_resource_package.cpp', profile.build_inputs(root))
