"""Documented Win32 device-name portability policy; no Windows IO claim."""
import hashlib
import json
from pathlib import Path
import sys
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import asset_directory as d
import asset_preflight as p

def asset(name, ancestry=None):
    ancestry=ancestry or ['RPK.BIN','fpack/test.fp']
    identity=json.dumps(['at1-resource-path-v1',ancestry,name],ensure_ascii=True,separators=(',',':')).encode()
    return dict(asset_id='at1:'+hashlib.sha256(identity).hexdigest(),logical_name=name,
                container_path=ancestry,archive_path=name,original_path=ancestry[-1],kind='opaque',
                source={'byte_offset':0,'size':4,'sha256':'1'*64},
                decoded={'codec':'identity','size':4,'sha256':'1'*64})

class PortableNames(unittest.TestCase):
    def test_superscript_devices_and_extensions_rejected(self):
        for prefix in ('COM','LPT'):
            for digit in '¹²³':
                for tail in ('','.tm2','.tar.gz'):
                    for stem in (prefix,prefix.lower()):
                        with self.subTest(stem=stem,digit=digit,tail=tail):
                            r=d.source_row(asset('ui/'+stem+digit+tail))
                            with self.assertRaisesRegex(ValueError,'^unsafe logical name$'):d.validate_rows([r],4)

    def test_archive_ancestry_also_rejected(self):
        for name in ('COM¹.fp','LPT²','nested/lpt³.tm2'):
            with self.subTest(name=name):
                r=d.source_row(asset('normal.tm2',['RPK.BIN',name]))
                with self.assertRaisesRegex(ValueError,'^unsafe logical name$'):d.validate_rows([r],4)

    def test_existing_names_unchanged(self):
        for name in ('res/TIM/font/A6_FONT.tm2','COM0.tm2','COM10.tm2','sampleCOM¹.tm2','my.LPT²','COM⁴.tm2'):
            with self.subTest(name=name):
                r=d.source_row(asset(name));self.assertEqual(d.validate_rows([r],4),[r])
        for name in ('COM1','lpt9.tm2','NUL.tar.gz','a/../b','ui/trailing.','ui/C:drive'):
            with self.subTest(name=name):
                with self.assertRaises(ValueError):d.validate_rows([d.source_row(asset(name))],4)

    def test_preflight_reports_metadata_rejection_without_io(self):
        row=asset('COM¹.tm2');catalog={'format':'at1-asset-registry-v1','schema_version':1,
            'source_binding':{'rpk_sha256':'1'*64},'assets':[row]}
        report=p.selection_report(catalog,asset_ids=[row['asset_id']])
        self.assertFalse(report['metadata_selection_valid'])
        self.assertEqual(report['assets'][0]['reason'],'unsafe logical name')
        self.assertFalse(report['payloads_read'])
