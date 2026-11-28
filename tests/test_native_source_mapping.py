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
    def test_current_checkout_has_single_owners_and_special_paths(self):
        pairs = MAPPING['tracked_mirrors']()
        self.assertEqual(pairs, {})
        # Independent examples: renamed HD destination and
        # the src/ canonical owner cannot be inferred from basenames alone.
        self.assertNotIn('native/at1_hd_replacement_stream.hpp', pairs)
        self.assertEqual(MAPPING['HD_NATIVE_SOURCES']['upstream/runtime/runtime/src/gs/gpu/replacement_stream.hpp'],
                         'runtime/src/gs/gpu/replacement_stream.hpp')
        self.assertNotIn('native/at1_player_settings.hpp', pairs)
        self.assertNotIn('src/pcsx2_replacement_key.hpp', pairs)
        self.assertEqual(MAPPING['HD_NATIVE_SOURCES']['upstream/runtime/runtime/src/gs/gpu/pcsx2_replacement_key.hpp'],
                         'runtime/src/gs/gpu/pcsx2_replacement_key.hpp')
        for public in (*MAPPING['DIRECT_NATIVE_SOURCES'],
                       *(p for p, path in MAPPING['package_native_sources']().items() if p == path),
                       'native/at1_battle_pointer.cpp'):
            self.assertNotIn(public, pairs)
            retired = MAPPING['native_mirrors'](Path(public).name)[public]
            self.assertFalse((ROOT / 'upstream/runtime' / retired).exists())
            self.assertTrue(MAPPING['direct_native_source'](ROOT, ROOT / 'upstream/runtime',
                (ROOT / 'upstream/runtime/CMakeLists.txt').read_text(), public).is_file())
        self.assertFalse((ROOT / 'native/at1_hd_sampling.wgsl').exists())
        self.assertNotIn(MAPPING['HD_SAMPLING_SOURCE'], pairs)
        self.assertNotIn('native/at1_hd_xxhash.h', pairs)
        self.assertNotIn('upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h', pairs)
        self.assertEqual(MAPPING['HD_NATIVE_SOURCES']['upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h'],
                         'runtime/src/gs/gpu/at1_hd_xxhash.h')
        # The persistent world and HiP owners are runtime headers, not direct
        # native adapters. Receipt coverage must not restore native duplicates.
        for name in ('at1_scene_source.hpp', 'at1_hip_scene.hpp', 'at1_hip_matrix_ref.hpp'):
            relative = 'runtime/include/' + name
            self.assertIn(relative, MAPPING['SCENE_CAMERA_HEADERS'])
            self.assertTrue((ROOT / 'upstream/runtime' / relative).is_file())
            self.assertFalse((ROOT / 'native' / name).exists())
        self.assertEqual(MAPPING['check'](ROOT), [])

    def test_build_and_package_use_shared_receipt_inventory(self):
        build = runpy.run_path(str(ROOT / 'tools/build_windows.py'))
        package = runpy.run_path(str(ROOT / 'tools/package_port.py'))
        self.assertEqual(list(build['native_profile_sources']().items()), list(MAPPING['native_profile_sources']().items()))
        self.assertEqual(list(package['package_native_sources']().items()), list(MAPPING['package_native_sources']().items()))
        self.assertEqual(package['HD_NATIVE_SOURCES'], build['HD_NATIVE_SOURCES'])
        self.assertEqual(build['HD_NATIVE_SOURCES'], MAPPING['HD_NATIVE_SOURCES'])
        for public, staged in package['package_native_sources']().items():
            if public == 'upstream/runtime/' + staged:
                self.assertNotIn(public, MAPPING['tracked_mirrors']())
                self.assertTrue((ROOT / public).is_file())

    def test_direct_owner_refuses_missing_registration_and_retired_copy(self):
        public = 'native/at1_ui_coordinates.hpp'
        marker = MAPPING['direct_cmake_source'](public)
        with tempfile.TemporaryDirectory(prefix='at1-source-owner-') as temp:
            root = Path(temp)
            runtime = root / 'upstream/runtime'
            path = put(root, public, b'canonical bytes\n')
            retired = runtime / MAPPING['native_mirrors'](Path(public).name)[public]
            shader = put(runtime, 'runtime/src/gs/gpu/hwdraw.wgsl', b'fn example() {}\n')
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
