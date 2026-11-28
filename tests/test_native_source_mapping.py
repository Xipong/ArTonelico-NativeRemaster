"""Mirror maintenance is exact-byte and never mutates runtime-owned sources."""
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
    def mirror_tree(self, root):
        runtime = root / 'upstream/runtime'
        for public, staged in MAPPING['tracked_mirrors']().items():
            data = ('fixture bytes: ' + public + '\r\n').encode()
            put(root, public, data)
            put(runtime, staged, data)
        for public, staged in MAPPING['embedded_sources']().items():
            put(root, public, b'fn example() {}\n')
            begin, end = MAPPING['embedded_markers'](public)
            put(runtime, staged, b'// assembly\n' + begin + b'fn example() {}\n' + end + b'// tail\n')
        return runtime

    def test_current_checkout_has_correct_complete_mirrors_and_special_paths(self):
        pairs = MAPPING['tracked_mirrors']()
        self.assertEqual(len(pairs), len(set(pairs.values())))
        # Independent examples: renamed HD destination and
        # the src/ canonical owner cannot be inferred from basenames alone.
        self.assertNotIn('native/at1_hd_replacement_stream.hpp', pairs)
        self.assertEqual(MAPPING['HD_NATIVE_SOURCES']['upstream/runtime/runtime/src/gs/gpu/replacement_stream.hpp'],
                         'runtime/src/gs/gpu/replacement_stream.hpp')
        self.assertEqual(pairs['native/at1_player_settings.hpp'], 'host/at1_player_settings.hpp')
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
        self.assertNotIn('native/at1_hd_sampling.wgsl', pairs)
        self.assertNotIn('native/at1_hd_xxhash.h', pairs)
        self.assertNotIn('upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h', pairs)
        self.assertEqual(MAPPING['HD_NATIVE_SOURCES']['upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h'],
                         'runtime/src/gs/gpu/at1_hd_xxhash.h')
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

    def test_check_reports_drift_and_missing_then_sync_restores_only_mirrors(self):
        with tempfile.TemporaryDirectory(prefix='at1-mirrors-') as temp:
            root = Path(temp)
            runtime = self.mirror_tree(root)
            pairs = MAPPING['tracked_mirrors']()
            (a, b), (c, d) = list(pairs.items())[:2]
            initial = (root / a).read_bytes()
            (runtime / b).write_bytes(b'drift')
            (runtime / d).unlink()
            shader = runtime / next(iter(MAPPING['embedded_sources']().values()))
            shader_bytes = shader.read_bytes()
            self.assertEqual(len(MAPPING['check'](root)), 2)
            self.assertEqual((runtime / b).read_bytes(), b'drift')
            self.assertEqual(MAPPING['sync'](root), 2)
            self.assertEqual(MAPPING['check'](root), [])
            self.assertEqual(MAPPING['sync'](root), 0)
            self.assertEqual((root / a).read_bytes(), initial)
            self.assertEqual((runtime / d).read_bytes(), (root / c).read_bytes())
            self.assertEqual(shader.read_bytes(), shader_bytes)

    def test_sync_assembles_edited_fragment_without_touching_shader_owner(self):
        with tempfile.TemporaryDirectory(prefix='at1-mirrors-') as temp:
            root = Path(temp)
            runtime = self.mirror_tree(root)
            source, target = next(iter(MAPPING['embedded_sources']().items()))
            canonical = root / source
            shader = runtime / target
            before = shader.read_bytes()
            canonical.write_bytes(b'fn example() { let edited = 1u; }\n')
            self.assertTrue(MAPPING['check'](root))
            self.assertEqual(MAPPING['sync'](root), 1)
            self.assertEqual(shader.read_bytes(), before.replace(
                b'fn example() {}\n', canonical.read_bytes()))
            self.assertEqual(MAPPING['check'](root), [])
            self.assertEqual(MAPPING['sync'](root), 0)

    def test_preflight_refuses_unsafe_or_ambiguous_sync_without_writes(self):
        for kind in ('canonical', 'mirror', 'ancestor', 'composed-shader',
                     'duplicate-fragment', 'duplicate-boundary', 'reversed-boundaries'):
            with self.subTest(kind=kind), tempfile.TemporaryDirectory(prefix='at1-mirrors-') as temp:
                root = Path(temp)
                runtime = self.mirror_tree(root)
                (a, b), (c, d) = list(MAPPING['tracked_mirrors']().items())[:2]
                drift = runtime / b
                drift.write_bytes(b'drift')
                if kind == 'canonical':
                    invalid = root / c
                    invalid.unlink()
                    invalid.symlink_to(root / a)
                elif kind == 'mirror':
                    invalid = runtime / d
                    invalid.unlink()
                    invalid.symlink_to(root / c)
                elif kind == 'ancestor':
                    invalid = runtime / 'runtime/include'
                    moved = root / 'elsewhere'
                    invalid.rename(moved)
                    invalid.symlink_to(moved, target_is_directory=True)
                else:
                    source, composed = next(iter(MAPPING['embedded_sources']().items()))
                    data = (root / source).read_bytes()
                    shader = runtime / composed
                    begin, end = MAPPING['embedded_markers'](source)
                    if kind == 'duplicate-fragment':
                        shader.write_bytes(shader.read_bytes() + data)
                    elif kind == 'duplicate-boundary':
                        shader.write_bytes(shader.read_bytes() + begin)
                    elif kind == 'reversed-boundaries':
                        shader.write_bytes(end + data + begin)
                    else:
                        shader.write_bytes(b'other shader')
                self.assertTrue(MAPPING['check'](root))
                with self.assertRaises(ValueError):
                    MAPPING['sync'](root)
                self.assertEqual(drift.read_bytes(), b'drift')


if __name__ == '__main__':
    unittest.main()
