"""Guard the opt-in QA hooks and require a physical integer depth payload."""
import hashlib
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/retail_workload'))
from build import PLANE_OWNERS, PLANE_PATCH, install_qa_patch
from plane_hashes import inspect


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
            self.assertIn('source.omit_raw=!read_physical_planes', encoder.read_text())
            self.assertIn('gpu::surface_state(s,true);', (tree / PLANE_OWNERS[1]).read_text())

    def test_physical_depth_must_be_present_once_per_shared_allocation(self):
        header = struct.pack('<8sIQ8sI', b'QAPLANES', 57, 1440, b'surfaces', 2)
        for color in (1, 2):
            header += struct.pack('<QQIIIIB', color, 3, 1, 58, 2, 1, 1)
        header += struct.pack('<I', 2)

        def make(raw):
            data = bytearray(header)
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
            capture.write_bytes(make(struct.pack('<I', 2) + words))
            result = inspect(capture)
            self.assertEqual(set(result['colors']), {1, 2})
            self.assertEqual(result['depths'][3]['r32'], hashlib.sha256(words).hexdigest())
            capture.write_bytes(make(struct.pack('<I', 0)))
            with self.assertRaisesRegex(ValueError, 'expected 2 physical texels, found 0'):
                inspect(capture)
