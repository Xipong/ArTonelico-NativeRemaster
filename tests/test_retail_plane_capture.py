"""Guard the opt-in QA hooks and require a physical integer depth payload."""
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/retail_workload'))
from build import PLANE_OWNERS, PLANE_PATCH, install_qa_patch, renderer_archive
from plane_hashes import CURRENT_STATE_VERSION, inspect


class RetailRendererArchive(unittest.TestCase):
    def test_static_only_and_supplied_sdk(self):
        from unittest.mock import patch

        with tempfile.TemporaryDirectory() as directory:
            tree = Path(directory)
            (tree / 'tools').mkdir()
            for name in ('build_vulkan.py', 'build_workspace.py', 'native_sources.py'):
                shutil.copyfile(ROOT / 'tools' / name, tree / 'tools' / name)
            tool = Path('upstream/runtime/core/tools/tkte_vulkan.py')
            (tree / tool).parent.mkdir(parents=True)
            shutil.copyfile(ROOT / tool, tree / tool)
            crate = tree / 'upstream/runtime/core/engine/vulkan'
            crate.mkdir(parents=True)
            lock = crate / 'Cargo.lock'
            lock.write_bytes(b'lock')
            (crate / 'Cargo.toml').touch()
            cache = tree / 'cache'
            archive = cache / 'cargo/release/libat1_vulkan.a'
            archive.parent.mkdir(parents=True)
            archive.write_bytes(b'production')
            with patch.object(subprocess, 'run') as cargo:
                manifest = cache / 'crate-source' / crate.relative_to(tree) / 'Cargo.toml'
                cargo.return_value.stdout = json.dumps({'reason': 'compiler-artifact',
                    'manifest_path': str(manifest), 'filenames': [str(archive)]}).encode()
                static, receipt = renderer_archive(tree, None, cache, 2)
                command = cargo.call_args.args[0]
                self.assertEqual(command[1:5], ['rustc', '--lib', '--crate-type', 'staticlib'])
                self.assertNotIn('shader-fixtures', command)
                self.assertEqual(static.read_bytes(), b'production')
                sdk = tree / 'sdk'
                (sdk / 'lib').mkdir(parents=True)
                supplied = sdk / 'lib' / archive.name
                shutil.copyfile(static, supplied)
                (sdk / 'build-receipt.json').write_text(json.dumps(receipt))
                self.assertEqual(renderer_archive(tree, sdk, cache, 2), (supplied, receipt))
                supplied.write_bytes(b'changed')
                with self.assertRaisesRegex(ValueError, 'library differs'):
                    renderer_archive(tree, sdk, cache, 2)
                lock.write_bytes(b'new inputs')
                with self.assertRaisesRegex(ValueError, 'selected revision'):
                    renderer_archive(tree, sdk, cache, 2)
                cargo.assert_called_once()


class RetailPlaneCapture(unittest.TestCase):
    def test_install_requires_all_native_owners(self):
        with tempfile.TemporaryDirectory() as directory:
            tree = Path(directory)
            for name in PLANE_OWNERS:
                dest = tree / name
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / name, dest)
            encoder = tree / PLANE_OWNERS[-1]
            original = encoder.read_text()
            encoder.write_text(original.replace('source.data=hw::scene_checkpoint_planes(surface);',
                                                'source.data=unrecognized_read_contract(surface);'))
            with self.assertRaises(subprocess.CalledProcessError):
                install_qa_patch(tree, PLANE_PATCH)
            self.assertEqual((tree / PLANE_OWNERS[0]).read_bytes(), (ROOT / PLANE_OWNERS[0]).read_bytes())
            encoder.write_text(original)
            install_qa_patch(tree, PLANE_PATCH)
            patched = encoder.read_text()
            self.assertLess(patched.index('if(read_physical_planes)source.omit_raw=false;'),
                            patched.index('if(source.omit_raw)state.count(0);'))
            self.assertIn('gpu::surface_state(s,true);', (tree / PLANE_OWNERS[1]).read_text())

    def test_physical_depth_must_be_present_once_per_shared_allocation(self):
        def make(raw, version=CURRENT_STATE_VERSION):
            data = bytearray(struct.pack('<8sIQ8sI', b'QAPLANES', version, 1440, b'surfaces', 2))
            for color in (1, 2):
                data.extend(struct.pack('<QQIIIIB', color, 3, 1, 58, 2, 1, 1))
            data.extend(struct.pack('<I', 2))
            for color in (1, 2):
                data.extend(struct.pack('<QQIIIIIfII', color, 3, 2, 1, 2, 1, 1, 1., 1, 1))
                data.extend(struct.pack('<III', 2, color, color))
                if color == 1:
                    data.extend(raw)
                    data.extend(struct.pack('<III', 2, 0, 0x3f000000))
            return bytes(data) + b'end\0\0\0\0\0'

        with tempfile.TemporaryDirectory() as directory:
            capture = Path(directory) / 'planes.bin'
            words = struct.pack('<II', 0, 0x800000)
            planes = struct.pack('<I', 2) + words
            capture.write_bytes(make(planes))
            result = inspect(capture)
            self.assertEqual(set(result['colors']), {1, 2})
            self.assertEqual(result['depths'][3]['r32'], hashlib.sha256(words).hexdigest())
            for version in (CURRENT_STATE_VERSION - 1, CURRENT_STATE_VERSION + 1):
                capture.write_bytes(make(planes, version))
                with self.assertRaisesRegex(ValueError, 'unsupported physical plane capture'):
                    inspect(capture)
            capture.write_bytes(make(struct.pack('<I', 0)))
            with self.assertRaisesRegex(ValueError, 'expected 2 physical texels, found 0'):
                inspect(capture)

    def test_only_d32_can_repeat_one_word(self):
        # Cross a hash chunk boundary and leave a partial chunk. Keep the
        # sign bit of negative zero even though its numerical value is zero.
        w, h = 513, 512
        n = w * h
        header = (struct.pack('<8sIQ8sI', b'QAPLANES', CURRENT_STATE_VERSION, 1440, b'surfaces', 1)
                  + struct.pack('<QQIIIIBI', 1, 3, 1, 58, w, h, 1, 1)
                  + struct.pack('<QQIIIIIfII', 1, 3, w, h, w, h, 1, 1., 1, 1))
        end = b'end' + bytes(5)
        raw = struct.pack('<I', n) + bytes(n * 4)
        word = struct.pack('<I', 0x80000000)
        single = struct.pack('<I', 1) + word
        full = struct.pack('<I', n) + word * n
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'planes.bin'
            path.write_bytes(header + raw + raw + full + end)
            expected = inspect(path)
            self.assertEqual(expected['depths'][3]['d32'], hashlib.sha256(memoryview(full)[4:]).hexdigest())
            path.write_bytes(header + raw + raw + single + end)
            self.assertEqual(inspect(path), expected)
            for planes in (single + raw + full, raw + single + full,
                           raw + raw + struct.pack('<I', 0), raw + raw + struct.pack('<III', 2, 0, 0),
                           raw + raw + struct.pack('<I', n + 1)):
                path.write_bytes(header + planes + end)
                with self.assertRaisesRegex(ValueError, 'physical texels'):
                    inspect(path)
            path.write_bytes(header + raw + raw + single[:-1])
            with self.assertRaisesRegex(ValueError, 'truncated physical plane capture'):
                inspect(path)
