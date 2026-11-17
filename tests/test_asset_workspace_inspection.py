import json
from pathlib import Path
import struct
import subprocess
import sys
import unittest
from unittest.mock import patch
import test_asset_directory as fixture
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import asset_workspace_inspection as inspector


def tim2():
    data=bytearray(80);data[:4]=b'TIM2';data[4]=4
    struct.pack_into('<H',data,6,1)
    struct.pack_into('<IIIHH',data,16,64,0,16,48,0)
    struct.pack_into('<4BHH',data,32,0,1,0,3,2,2)
    return bytes(data)

class InspectionTests(unittest.TestCase):
    def test_byte_only_statuses_and_exact_parser_metadata(self):
        self.assertEqual(inspector.inspect_bytes(None),{'status':'missing'})
        self.assertEqual(inspector.inspect_bytes(b'opaque.tm2')['status'],'unrecognized')
        self.assertEqual(inspector.inspect_bytes(b'TIM2')['status'],'malformed_envelope')
        unsupported=bytearray(tim2());unsupported[4]=7
        self.assertEqual(inspector.inspect_bytes(bytes(unsupported))['status'],'unsupported_envelope')
        result=inspector.inspect_bytes(tim2())
        self.assertEqual(result['status'],'envelope_inspected')
        self.assertEqual(result['metadata'],inspector.inspect_tim2(tim2()))
        self.assertEqual(result['metadata']['pictures'][0]['clut_colors'],0)

    def test_clut_metadata_is_not_palette_or_alpha_conversion(self):
        data=bytearray(tim2());data.extend(bytes(192))
        struct.pack_into('<IIIHH',data,16,256,192,16,48,48)
        data[34]=3;data[35]=4
        struct.pack_into('<QQ',data,40,0xffffffffffffffff,0x123456789abcdef0)
        result=inspector.inspect_bytes(bytes(data))
        picture=result['metadata']['pictures'][0]
        self.assertEqual((picture['clut_colors'],picture['clut_bytes']),(48,192))
        self.assertEqual(picture['tex0'],'ffffffffffffffff')
        self.assertEqual(picture['tex1'],'123456789abcdef0')
        self.assertEqual(result['metadata']['pixel_decode'],'not_requested')

    def test_metadata_expansion_budget_is_not_format_verdict(self):
        data=bytearray(tim2());struct.pack_into('<H',data,6,4097)
        with patch.object(inspector,'inspect_tim2',side_effect=AssertionError('must not allocate')):
            self.assertEqual(inspector.inspect_bytes(bytes(data))['status'],'inspection_budget_exceeded')
        class Captured:
            entries=({'asset_id':'a'},{'asset_id':'b'})
            def get(self,key):return tim2()
        with patch.object(inspector,'MAX_REPORT_PICTURES',1):
            rows=inspector.inspect_snapshot(Captured())['assets']
        self.assertEqual([r['inspection']['status'] for r in rows],['envelope_inspected','inspection_budget_exceeded'])
        unsupported=bytearray(data);unsupported[4]=7
        self.assertEqual(inspector.inspect_bytes(bytes(unsupported))['status'],'unsupported_envelope')

    def test_captured_bytes_not_reopened_or_replaced(self):
        f=fixture.WorkspaceTests();f.setUp();self.addCleanup(f.doCleanups)
        manifest=f.export();row=manifest['assets'][0]
        (f.work/row['file']).write_bytes(tim2())
        (f.work/manifest['assets'][1]['file']).unlink()
        snapshot=fixture.m.DirectorySnapshot(f.work,f.document)
        (f.work/row['file']).write_bytes(b'now malformed')
        with patch('builtins.open',side_effect=AssertionError('unexpected IO')),patch('os.open',side_effect=AssertionError('unexpected IO')):
            result=inspector.inspect_snapshot(snapshot)
        self.assertEqual([r['inspection']['status'] for r in result['assets']],['envelope_inspected','missing'])
        self.assertEqual(result['assets'][0]['captured_bytes'],80)
        self.assertTrue(result['assets'][0]['digest_changed'])
        self.assertEqual(result['gameplay_compatibility'],'not_evaluated')

    def test_cli_metadata_only_and_no_writes(self):
        f=fixture.WorkspaceTests();f.setUp();self.addCleanup(f.doCleanups)
        manifest=f.export();(f.work/manifest['assets'][0]['file']).write_bytes(tim2())
        before={p.relative_to(f.root):p.read_bytes() for p in f.root.rglob('*') if p.is_file()}
        run=subprocess.run([sys.executable,inspector.__file__,'--workspace',str(f.work),'--catalog',str(f.catalog)],capture_output=True,text=True)
        self.assertEqual(run.returncode,0,run.stderr)
        result=json.loads(run.stdout)
        self.assertEqual([r['inspection']['status'] for r in result['assets']],['envelope_inspected','unrecognized'])
        self.assertFalse(result['writes_performed']);self.assertEqual(result['pixel_decode'],'not_performed')
        self.assertEqual(before,{p.relative_to(f.root):p.read_bytes() for p in f.root.rglob('*') if p.is_file()})
