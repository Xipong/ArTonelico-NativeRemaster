import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools'))
from unittest.mock import patch

spec=importlib.util.spec_from_file_location('asset_directory',Path(__file__).resolve().parents[2]/'tools/asset_directory.py')
m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
def digest(data): return hashlib.sha256(data).hexdigest()
class WorkspaceTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name);self.source=self.root/'RPK.BIN';self.original=bytes(range(256))*32
        self.source.write_bytes(self.original);self.catalog=self.root/'catalog.json';self.work=self.root/'edit';self.out=self.root/'new-rpk.bin'
        rows=[]
        for i in range(2):
            name=f'ui/panel{i}.tm2';ancestry=['RPK.BIN','fpack/ui.fp']
            token=digest(json.dumps(['at1-resource-path-v1',ancestry,name],ensure_ascii=True,separators=(',',':')).encode())
            rows.append(dict(asset_id='at1:'+token,container_path=ancestry,archive_path=name,original_path='fpack/ui.fp',kind='texture',decoded={'codec':'identity','size':512,'sha256':digest(self.original[100+i*1024:612+i*1024])},source={'byte_offset':100+i*1024,'size':512,'sha256':digest(self.original[100+i*1024:612+i*1024])}))
        self.rows=rows;self.document={'format':'at1-asset-registry-v1','schema_version':1,'source_binding':{'rpk_sha256':digest(self.original),'elf_sha256':'1'*64},'assets':rows}
        self.catalog.write_text(json.dumps(self.document))
    def export(self):return m.export(self.source,self.catalog,self.work,[r['asset_id'] for r in self.rows])

    def test_competing_destination_wins_without_overwrite(self):
        original_rename=m.rename_new
        def race(fd,old,new):
            if new==self.work.name:
                self.work.mkdir();(self.work/'winner').write_bytes(b'keep')
            return original_rename(fd,old,new)
        with patch.object(m,'rename_new',side_effect=race):
            with self.assertRaises(FileExistsError):self.export()
        self.assertEqual((self.work/'winner').read_bytes(),b'keep')
        self.assertFalse((self.work/'workspace.json').exists())
