import json
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch
from test_asset_directory import WorkspaceTests
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools'))
import asset_workspace_audit as audit
m=audit.directory

class AuditTests(unittest.TestCase):
    def setUp(self):
        self.f=WorkspaceTests('test_directory_rename_cannot_switch_snapshot_owner');self.f.setUp();self.addCleanup(self.f.doCleanups)
        self.manifest=self.f.export()

    def test_changed_and_missing_are_not_gameplay_verdict(self):
        first,second=self.manifest['assets']
        (self.f.work/first['file']).write_bytes(b'edited and resized')
        (self.f.work/second['file']).unlink()
        out=audit.audit(self.f.work,self.f.document)
        self.assertEqual((out['captured'],out['missing'],out['digest_changed'],out['digest_unchanged']),(1,1,1,0))
        self.assertEqual(out['gameplay_compatibility'],'not_evaluated')
        self.assertEqual(out['source_rpk_verification'],'not_performed')
        self.assertEqual(out['assets'][0]['original_bytes'],512)
        self.assertEqual(out['assets'][0]['captured_bytes'],18)
        self.assertIsNone(out['assets'][1]['captured_sha256'])
        self.assertIsNone(out['assets'][1]['digest_changed'])

    def test_report_metadata_is_immutable_and_capture_stable(self):
        snapshot=m.DirectorySnapshot(self.f.work,self.f.document)
        rows=snapshot.entries
        self.assertIsInstance(rows,tuple)
        with self.assertRaises(TypeError):rows[0]['file']='other'
        (self.f.work/rows[0]['file']).write_bytes(b'later mutation')
        self.assertFalse(rows[0]['digest_changed'])
        self.assertEqual(rows[0]['captured_sha256'],snapshot.digests[rows[0]['asset_id']])
        self.assertEqual(len(snapshot.get(rows[0]['asset_id'])),512)

    def test_one_manifest_read_no_second_path_snapshot(self):
        calls=[];original=m.bounded_at
        def observe(root,name,limit):calls.append(name);return original(root,name,limit)
        with patch.object(m,'bounded_at',side_effect=observe):out=audit.audit(self.f.work,self.f.document)
        self.assertEqual(calls,['workspace.json']+[r['file'] for r in self.manifest['assets']])
        self.assertEqual(out['digest_unchanged'],2)

    def test_rename_during_capture_uses_original_owner(self):
        original=m.os.open;swapped=False
        first=self.manifest['assets'][0]
        def race(name,flags,*args,**kwargs):
            nonlocal swapped
            if name==Path(first['file']).name and kwargs.get('dir_fd') is not None and not swapped:
                swapped=True;self.f.work.rename(self.f.root/'prior')
                self.f.work.mkdir();(self.f.work/'workspace.json').write_text('{}')
            return original(name,flags,*args,**kwargs)
        with patch.object(m.os,'open',side_effect=race):out=audit.audit(self.f.work,self.f.document)
        self.assertTrue(swapped);self.assertEqual(out['digest_unchanged'],2)
        self.assertEqual(out['assets'][0]['file'],first['file'])

    def test_cli_has_no_asset_output_or_writes(self):
        before={p.relative_to(self.f.root):p.read_bytes() for p in self.f.root.rglob('*') if p.is_file()}
        result=subprocess.run([sys.executable,str(Path(audit.__file__)),'--workspace',str(self.f.work),'--catalog',str(self.f.catalog)],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        report=json.loads(result.stdout);self.assertFalse(report['writes_performed'])
        self.assertEqual(report['digest_unchanged'],2)
        self.assertEqual({p.relative_to(self.f.root):p.read_bytes() for p in self.f.root.rglob('*') if p.is_file()},before)
        self.assertEqual(set(report['assets'][0]),{'asset_id','file','present','original_bytes','original_sha256','captured_bytes','captured_sha256','digest_changed'})
