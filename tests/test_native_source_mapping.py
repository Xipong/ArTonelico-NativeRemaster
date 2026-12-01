"""Native source receipts use one owner; obsolete copies are rejected."""
from pathlib import Path
import runpy
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MAPPING = runpy.run_path(str(ROOT / 'tools/native_sources.py'))


def put(root, path, data):
    file = root / path
    file.parent.mkdir(parents=True, exist_ok=True)
    file.write_bytes(data)
    return file


class NativeSourceMapping(unittest.TestCase):
    def test_current_source_inventory_resolves_to_readable_inputs(self):
        # The source manifest is input to the builder/exporter. Its result matters;
        # directories, mirror policy and a frozen roster are not test contracts.
        sources = MAPPING['package_native_sources']()
        self.assertTrue(sources)
        for public in sources:
            with self.subTest(source=public):
                self.assertTrue((ROOT / public).read_bytes())
        self.assertEqual(MAPPING['check'](ROOT), [])

    def test_build_and_export_bind_source_contents(self):
        import hashlib
        build = runpy.run_path(str(ROOT / 'tools/build_windows.py'))
        sources = build['validate_native_sources'](ROOT / 'upstream/runtime')
        self.assertTrue(sources)
        for public, digest in sources.items():
            with self.subTest(source=public):
                self.assertEqual(digest, hashlib.sha256((ROOT / public).read_bytes()).hexdigest())

    def test_direct_owner_refuses_missing_registration_and_retired_copy(self):
        public = 'native/at1_ui_coordinates.hpp'
        marker = MAPPING['direct_cmake_source'](public)
        with tempfile.TemporaryDirectory(prefix='at1-source-owner-') as temp:
            root = Path(temp)
            runtime = root / 'upstream/runtime'
            path = put(root, public, b'canonical bytes\n')
            retired = runtime / MAPPING['native_mirrors'](Path(public).name)[public]
            shader = put(runtime, 'runtime/src/render/gpu/hwdraw.wgsl', b'fn example() {}\n')
            self.assertEqual(MAPPING['direct_native_source'](root, runtime, marker, public), path)
            with self.assertRaisesRegex(ValueError, 'absent from runtime CMake'):
                MAPPING['direct_native_source'](root, runtime, '', public)
            for data in (path.read_bytes(), b'drift'):
                put(runtime, MAPPING['native_mirrors'](Path(public).name)[public], data)
                with self.assertRaisesRegex(ValueError, 'retired native runtime mirror'):
                    MAPPING['direct_native_source'](root, runtime, marker, public)
                self.assertEqual(retired.read_bytes(), data)
                retired.unlink()
            retired.symlink_to(path)
            with self.assertRaisesRegex(ValueError, 'retired native runtime mirror'):
                MAPPING['direct_native_source'](root, runtime, marker, public)
            retired.unlink()
            self.assertEqual(shader.read_bytes(), b'fn example() {}\n')
            self.assertEqual(path.read_bytes(), b'canonical bytes\n')

    def test_direct_owner_refuses_missing_or_linked_source(self):
        public = 'native/at1_ui_coordinates.hpp'
        marker = MAPPING['direct_cmake_source'](public)
        with tempfile.TemporaryDirectory(prefix='at1-source-owner-') as temp:
            root = Path(temp)
            runtime = root / 'upstream/runtime'
            path = put(root, public, b'canonical')
            path.unlink()
            with self.assertRaisesRegex(ValueError, 'source missing'):
                MAPPING['direct_native_source'](root, runtime, marker, public)
            other = put(root, 'elsewhere', b'canonical')
            path.symlink_to(other)
            with self.assertRaisesRegex(ValueError, 'symlink'):
                MAPPING['direct_native_source'](root, runtime, marker, public)
            path.unlink()
            path.parent.rmdir()
            other_dir = root / 'other-native'
            other_dir.mkdir()
            (other_dir / path.name).write_bytes(b'canonical')
            path.parent.symlink_to(other_dir, target_is_directory=True)
            with self.assertRaisesRegex(ValueError, 'symlink'):
                MAPPING['direct_native_source'](root, runtime, marker, public)


if __name__ == '__main__':
    unittest.main()
