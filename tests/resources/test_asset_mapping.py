"""Canonical row projection shared by exporter, snapshot and selection tools."""
import copy
import sys
from pathlib import Path
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools'))
import asset_directory as m

class MappingTests(unittest.TestCase):
    def row(self,codec='identity',nested=True):
        name='res/TIM/sample.tm2'+('.lzr' if codec=='LZR' else '')
        return dict(asset_id='at1:'+'1'*64,container_path=['RPK.BIN','fpack/test.fp'] if nested else ['RPK.BIN'],
                    archive_path=name if nested else None,original_path='fpack/test.fp' if nested else name,
                    source={'byte_offset':12,'size':4,'sha256':'2'*64},
                    decoded={'codec':codec,'size':8,'sha256':'3'*64})

    def test_projected_metadata_and_paths(self):
        for codec in ('identity','LZR'):
            for nested in (False,True):
                r=self.row(codec,nested);out=m.source_row(r)
                self.assertEqual(out,dict(asset_id=r['asset_id'],container_path=r['container_path'],
                    name=r['archive_path'] or r['original_path'],offset=12,size=4,original_sha256='2'*64,
                    codec=codec,decoded_size=8,decoded_sha256='3'*64,
                    file='assets/'+('fpack/test.fp/' if nested else '')+'res/TIM/sample.tm2'))

    def test_projection_preserves_input_and_rejects_invalid_identity_at_admission(self):
        r=self.row();before=copy.deepcopy(r)
        a=m.source_row(r)
        self.assertEqual(r,before)
        # Projection intentionally does not replace admission/ID validation.
        with self.assertRaisesRegex(ValueError,'identity differs'):
            m.validate_rows([a],1024)
