import copy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch
from test_asset_directory import WorkspaceTests
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import asset_preflight as plan

class PreflightTests(unittest.TestCase):
    def setUp(self):
        self.fixture=WorkspaceTests('test_directory_rename_cannot_switch_snapshot_owner')
        self.fixture.setUp();self.addCleanup(self.fixture.doCleanups)
        self.catalog=copy.deepcopy(self.fixture.document)
        for r in self.catalog['assets']:r['logical_name']=r['archive_path']
        self.ids=[r['asset_id'] for r in self.catalog['assets']]

    def test_exact_import_rows_no_io(self):
        actual=self.fixture.export()
        with patch.object(plan.directory,'regular',side_effect=AssertionError('payload IO')):
            report=plan.selection_report(self.catalog,asset_ids=self.ids)
        self.assertEqual(report['source_verification'],'not_performed')
        self.assertEqual(report['metadata_eligible'],2)
        self.assertEqual(report['selection_conflicts'],[])
        self.assertFalse(report['payloads_read']);self.assertFalse(report['writes_performed'])
        for a,b in zip(report['assets'],actual['assets']):
            for x in ('asset_id','file','codec'):self.assertEqual(a[x],b[x])
            self.assertEqual(a['encoded_bytes'],b['size'])
            self.assertEqual(a['decoded_bytes'],b['decoded_size'])

    def test_prefix_and_selector_errors(self):
        self.assertEqual(plan.selection_report(self.catalog,prefixes=['ui/panel0'])['selected'],1)
        for kwargs in ({},{'asset_ids':self.ids,'prefixes':['ui/']},{'prefixes':['']},
                       {'prefixes':['none']},{'asset_ids':[self.ids[0]]*2},
                       {'asset_ids':['at1:'+'0'*64]}):
            with self.assertRaises(ValueError):plan.selection_report(self.catalog,**kwargs)

    def test_rejections_and_conflicts(self):
        for change in ('container','oversize','malformed','codec'):
            c=copy.deepcopy(self.catalog);r=c['assets'][0]
            if change=='container':r['kind']='container'
            if change=='oversize':r['decoded']['size']=plan.directory.MAX_ASSET+1
            if change=='malformed':r.pop('source')
            if change=='codec':r['decoded']['codec']='other'
            out=plan.selection_report(c,asset_ids=self.ids)
            self.assertEqual(out['rejected'],1);self.assertTrue(out['assets'][0]['reason'])
        c=copy.deepcopy(self.catalog);c['assets'][1]['source']['byte_offset']=101
        out=plan.selection_report(c,asset_ids=self.ids)
        self.assertEqual(out['selection_conflicts'],['overlapping selected assets/containers'])
        with patch.object(plan.directory,'MAX_SNAPSHOT',100):
            self.assertFalse(plan.selection_report(self.catalog,asset_ids=self.ids)['fits_directory_snapshot_budget'])

    def test_missing_or_ambiguous_catalog(self):
        c=copy.deepcopy(self.catalog);c['assets'].append(c['assets'][0])
        with self.assertRaisesRegex(ValueError,'ambiguous'):plan.selection_report(c,asset_ids=self.ids)
        for value in ({},None,{'format':'other'}):
            with self.assertRaises(ValueError):plan.selection_report(value,asset_ids=self.ids)

    def test_cli_reads_only_catalog(self):
        self.fixture.catalog.write_text(json.dumps(self.catalog))
        source_hash=hashlib.sha256(self.fixture.source.read_bytes()).hexdigest()
        before={p.relative_to(self.fixture.root) for p in self.fixture.root.rglob('*')}
        tool=Path(plan.__file__)
        result=subprocess.run([sys.executable,str(tool),'--catalog',str(self.fixture.catalog),'--prefix','ui/'],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(json.loads(result.stdout)['selected'],2)
        self.assertEqual({p.relative_to(self.fixture.root) for p in self.fixture.root.rglob('*')},before)
        self.assertEqual(hashlib.sha256(self.fixture.source.read_bytes()).hexdigest(),source_hash)
        self.fixture.source.unlink() # Source unavailable: metadata plan must still be explicit.
        result=subprocess.run([sys.executable,str(tool),'--catalog',str(self.fixture.catalog),'--asset-id',self.ids[0]],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(json.loads(result.stdout)['source_verification'],'not_performed')
    def test_selection_and_catalog_budgets(self):
        with patch.object(plan.directory,'MAX_ENTRIES',1):
            with self.assertRaisesRegex(ValueError,'oversized'):plan.selection_report(self.catalog,prefixes=['ui/'])
        with patch.object(plan,'MAX_CATALOG_ENTRIES',1):
            with self.assertRaisesRegex(ValueError,'catalog assets'):plan.selection_report(self.catalog,asset_ids=[self.ids[0]])
        with self.assertRaisesRegex(ValueError,'bounds'):
            plan.selection_report(self.catalog,prefixes=[str(i) for i in range(65)])
        self.assertEqual(plan.selection_report(self.catalog,prefixes=['ui/','ui/panel'])['selected'],2)
        self.assertTrue(plan.selection_report(self.catalog,asset_ids=self.ids)['metadata_selection_valid'])
    def test_stdin_cli_and_original_path_mode_match(self):
        self.fixture.catalog.write_text(json.dumps(self.catalog))
        args=[sys.executable,str(Path(plan.__file__)),'--prefix','ui/','--catalog']
        file_result=subprocess.run(args+[str(self.fixture.catalog)],capture_output=True)
        stream_result=subprocess.run(args+['-'],input=json.dumps(self.catalog).encode(),capture_output=True)
        self.assertEqual(file_result.returncode,0,file_result.stderr)
        self.assertEqual(stream_result.returncode,0,stream_result.stderr)
        self.assertEqual(file_result.stdout,stream_result.stdout)

    def test_stdin_does_not_enter_filesystem_backend(self):
        import io
        import contextlib
        import types
        stream=types.SimpleNamespace(buffer=io.BytesIO(json.dumps(self.catalog).encode()))
        out=io.StringIO()
        with patch.object(plan.sys,'stdin',stream),patch.object(plan.sys,'platform','win32'),\
             patch.object(plan.directory,'load_json',side_effect=AssertionError('filesystem read')),\
             patch.object(plan.directory,'directory_fd',side_effect=AssertionError('directory open')),\
             contextlib.redirect_stdout(out):
            self.assertEqual(plan.main(['--catalog','-','--prefix','ui/']),0)
        self.assertEqual(json.loads(out.getvalue())['source_verification'],'not_performed')

    def test_stdin_bounds_duplicate_empty_and_invalid(self):
        args=[sys.executable,str(Path(plan.__file__)),'--catalog','-','--prefix','ui/']
        for data,expected in [(b' ' *((8<<20)+1),b'catalog stdin exceeds size limit'),
                              (b'{"format":1,"format":2}',b'duplicate JSON key'),
                              (b'',b'Expecting value'),(b'[]',b'unsupported asset catalog')]:
            result=subprocess.run(args,input=data,capture_output=True)
            self.assertNotEqual(result.returncode,0)
            self.assertIn(expected,result.stderr)
            self.assertEqual(result.stdout,b'')
