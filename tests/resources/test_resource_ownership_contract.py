"""Characterize legacy discovery vs captured-byte ownership; no runtime changes."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import tempfile
import unittest
import test_artonelico_resources as legacy
import test_asset_directory as directory

class ResourceOwnershipTests(unittest.TestCase):
    def source(self,root):
        legacy.synthetic_root(root)
        return legacy.at.Source(root)

    def test_discovery_binding_does_not_revalidate_replaced_path(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d);source=self.source(root);entry=source.entries[0]
            captured=source.read(entry);binding=dict(source.binding)
            original=(root/'RPK.BIN').read_bytes()
            replacement=bytearray(original)
            replacement[entry.offset:entry.offset+entry.size]=b'X'*entry.size
            other=root/'replacement.bin';other.write_bytes(replacement)
            other.replace(root/'RPK.BIN')
            self.assertEqual(source.read(entry),b'X'*entry.size)
            self.assertEqual(source.binding,binding)
            self.assertNotEqual(hashlib.sha256(replacement).hexdigest(),binding['rpk_sha256'])
            self.assertEqual(captured,original[entry.offset:entry.offset+entry.size])

    def test_in_place_write_is_not_prevented_by_discovery_binding(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d);source=self.source(root);entry=source.entries[0]
            prior=source.read(entry);binding=dict(source.binding)
            with (root/'RPK.BIN').open('r+b') as stream:
                stream.seek(entry.offset);stream.write(b'Z'*entry.size)
            self.assertEqual(source.read(entry),b'Z'*entry.size)
            self.assertEqual(source.binding,binding)
            self.assertNotEqual(source.read(entry),prior)
            (root/'RPK.BIN').write_bytes(b'')
            with self.assertRaisesRegex(legacy.at.FormatError,'^Truncated resource:'):
                source.read(entry)

    def test_directory_capture_owns_bytes_not_future_path(self):
        f=directory.WorkspaceTests();f.setUp();self.addCleanup(f.doCleanups)
        manifest=f.export();row=manifest['assets'][0];key=row['asset_id']
        before=directory.m.DirectorySnapshot(f.work,f.document)
        prior=before.get(key);prior_digest=before.digests[key]
        path=f.work/row['file'];replacement=path.with_name('replacement.bin')
        replacement.write_bytes(b'changed local edit');replacement.replace(path)
        after=directory.m.DirectorySnapshot(f.work,f.document)
        self.assertEqual(before.get(key),prior)
        self.assertEqual(before.digests[key],prior_digest)
        self.assertEqual(after.get(key),b'changed local edit')
        self.assertNotEqual(after.digests[key],prior_digest)
        self.assertTrue(after.entries[0]['digest_changed'])
        path.unlink()
        self.assertEqual(before.get(key),prior)
        self.assertIsNone(directory.m.DirectorySnapshot(f.work,f.document).get(key))
