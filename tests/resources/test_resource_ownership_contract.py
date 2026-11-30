"""Captured resource bytes remain usable after their source path changes."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import unittest
import test_asset_directory as directory

class ResourceOwnershipTests(unittest.TestCase):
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
