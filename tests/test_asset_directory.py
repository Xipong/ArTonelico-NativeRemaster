import copy
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from unittest.mock import patch

spec=importlib.util.spec_from_file_location('asset_directory',Path(__file__).resolve().parents[1]/'tools/asset_directory.py')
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
    def test_import_and_immutable_edits_without_repack(self):
        manifest=self.export();key=self.rows[0]['asset_id'];file=self.work/manifest['assets'][0]['file']
        original=m.DirectorySnapshot(self.work,self.document)
        self.assertEqual(original.get(key),self.original[100:612])
        edited=b'new PC bytes may have a different size'
        file.write_bytes(edited)
        snapshot=m.DirectorySnapshot(self.work,self.document)
        self.assertEqual(snapshot.get(key),edited)
        self.assertEqual(snapshot.digests[key],digest(edited))
        self.assertEqual(original.get(key),self.original[100:612])
        file.write_bytes(b'changed after snapshot')
        self.assertEqual(snapshot.get(key),edited)
        self.assertEqual(self.source.read_bytes(),self.original)
        self.assertFalse(self.out.exists())
    def test_missing_unknown_fallback_and_bad_files(self):
        manifest=self.export();key=self.rows[0]['asset_id'];file=self.work/manifest['assets'][0]['file']
        file.unlink();snapshot=m.DirectorySnapshot(self.work,self.document)
        self.assertIsNone(snapshot.get(key));self.assertIsNone(snapshot.get('at1:'+'0'*64))
        file.symlink_to(self.root/'missing')
        with self.assertRaises(ValueError):m.DirectorySnapshot(self.work,self.document)
        file.unlink();file.write_bytes(b'')
        with self.assertRaises(ValueError):m.DirectorySnapshot(self.work,self.document)
    def test_identity_codec_and_source_binding(self):
        self.export()
        for mutate in (lambda d:d['source_binding'].update(rpk_sha256='0'*64),lambda d:d['assets'][0]['source'].update(sha256='0'*64),lambda d:d['assets'][0]['decoded'].update(codec='unknown'),lambda d:d['assets'][0].update(kind='container'),lambda d:d['assets'].append(copy.deepcopy(d['assets'][0]))):
            catalog=copy.deepcopy(self.document);mutate(catalog)
            with self.assertRaises(ValueError):m.DirectorySnapshot(self.work,catalog)
    def test_manifest_path_overlap_size_and_duplicate_refusal(self):
        self.export();p=self.work/'workspace.json';original=p.read_bytes()
        for mutate in (lambda d:d['assets'][0].update(file='../escape'),lambda d:d['assets'][1].update(offset=100),lambda d:d['assets'][0].update(size=True),lambda d:d['assets'][0].update(name='other'),lambda d:d['assets'].append(copy.deepcopy(d['assets'][0]))):
            doc=json.loads(original);mutate(doc);p.write_text(json.dumps(doc))
            with self.assertRaises(ValueError):m.DirectorySnapshot(self.work,self.document)
        p.write_text('{"format":1,"format":2}')
        with self.assertRaises(ValueError):m.DirectorySnapshot(self.work,self.document)
    def test_export_no_overwrite_or_bad_source(self):
        self.export()
        with self.assertRaises(FileExistsError):self.export()
        with patch.object(m,'MAX_ASSET',8):
            with self.assertRaises(ValueError):m.DirectorySnapshot(self.work,self.document)
        self.assertEqual(self.source.read_bytes(),self.original)
    def test_export_unsupported_codec_and_asset_digest_cleanup(self):
        for mutate in (lambda d:d['assets'][0]['decoded'].update(codec='unknown'),lambda d:d['assets'][0]['source'].update(sha256='0'*64)):
            doc=copy.deepcopy(self.document);mutate(doc);self.catalog.write_text(json.dumps(doc))
            with self.assertRaises(ValueError):self.export()
            self.assertFalse(self.work.exists())

    def test_lzr_decodes_once_into_named_pc_asset(self):
        import struct
        raw=b'independent literal bytes'
        bits=2*len(raw)
        compressed=b'LZR\0'+struct.pack('<III',bits,len(raw),len(raw))+bytes((bits+7)//8)+raw
        self.source.write_bytes(compressed)
        name='ui/panel.tm2.lzr';ancestry=['RPK.BIN','fpack/ui.fp']
        token=digest(json.dumps(['at1-resource-path-v1',ancestry,name],ensure_ascii=True,separators=(',',':')).encode())
        row=dict(asset_id='at1:'+token,container_path=ancestry,archive_path=name,original_path='fpack/ui.fp',kind='opaque',decoded={'codec':'LZR','size':len(raw),'sha256':digest(raw)},source={'byte_offset':0,'size':len(compressed),'sha256':digest(compressed)})
        catalog={**self.document,'source_binding':{'rpk_sha256':digest(compressed)},'assets':[row]}
        self.catalog.write_text(json.dumps(catalog))
        manifest=m.export(self.source,self.catalog,self.work,[row['asset_id']])
        self.assertEqual(manifest['assets'][0]['file'],'assets/fpack/ui.fp/ui/panel.tm2')
        snapshot=m.DirectorySnapshot(self.work,catalog)
        self.assertEqual(snapshot.get(row['asset_id']),raw)
        self.assertEqual(self.source.read_bytes(),compressed)

    def test_aggregate_budget_and_case_collision(self):
        self.export()
        with patch.object(m,'MAX_SNAPSHOT',1000):
            with self.assertRaisesRegex(ValueError,'budget'):m.DirectorySnapshot(self.work,self.document)
        catalog=copy.deepcopy(self.document);row=catalog['assets'][1]
        row['archive_path']=catalog['assets'][0]['archive_path'].upper()
        row['asset_id']='at1:'+digest(json.dumps(['at1-resource-path-v1',row['container_path'],row['archive_path']],ensure_ascii=True,separators=(',',':')).encode())
        self.catalog.write_text(json.dumps(catalog))
        with self.assertRaisesRegex(ValueError,'colliding'):
            m.export(self.source,self.catalog,self.root/'case',[r['asset_id'] for r in catalog['assets']])
        self.assertFalse((self.root/'case').exists())

    def test_symlink_swap_at_open_never_reads_foreign_file(self):
        manifest=self.export();path=self.work/manifest['assets'][0]['file']
        victim=self.root/'victim';victim.write_bytes(b'foreign bytes')
        original_open=m.os.open;swapped=False
        def race(name,flags,*args,**kwargs):
            nonlocal swapped
            if name==path.name and kwargs.get('dir_fd') is not None and not swapped:
                swapped=True;path.unlink();path.symlink_to(victim)
            return original_open(name,flags,*args,**kwargs)
        with patch.object(m.os,'open',side_effect=race):
            with self.assertRaises(ValueError):m.DirectorySnapshot(self.work,self.document)
        self.assertTrue(swapped);self.assertEqual(victim.read_bytes(),b'foreign bytes')

    def test_failure_does_not_delete_inserted_foreign_stage_entry(self):
        original_write=m.write_new;calls=0
        def failure(fd,name,data):
            nonlocal calls
            calls+=1
            if calls==2:
                original_write(fd,'foreign-note',b'keep')
                raise OSError('injected second write failure')
            return original_write(fd,name,data)
        with patch.object(m,'write_new',side_effect=failure):
            with self.assertRaises(OSError):self.export()
        self.assertFalse(self.work.exists())
        stages=list(self.root.glob('.at1-import-*'));self.assertEqual(len(stages),1)
        self.assertEqual((stages[0]/'foreign-note').read_bytes(),b'keep')
        self.assertFalse((stages[0]/'workspace.json').exists())
        self.assertEqual(self.source.read_bytes(),self.original)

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

    def test_partial_manifest_is_not_published_as_completion(self):
        original_write=m.write_new
        def fail(fd,name,data):
            if name.startswith('.workspace-'):
                original_write(fd,name,data[:10]);raise OSError('injected marker failure')
            return original_write(fd,name,data)
        with patch.object(m,'write_new',side_effect=fail):
            with self.assertRaises(OSError):self.export()
        self.assertFalse(self.work.exists())
        stage=next(self.root.glob('.at1-import-*'))
        self.assertFalse((stage/'workspace.json').exists())
        with self.assertRaises(FileNotFoundError):m.DirectorySnapshot(stage,self.document)

    def test_directory_rename_cannot_switch_snapshot_owner(self):
        manifest=self.export();row=manifest['assets'][0];path=self.work/row['file']
        original_open=m.os.open;swapped=False
        def race(name,flags,*args,**kwargs):
            nonlocal swapped
            if name==path.name and kwargs.get('dir_fd') is not None and not swapped:
                swapped=True;self.work.rename(self.root/'previous-owner')
                path.parent.mkdir(parents=True);path.write_bytes(b'different directory')
            return original_open(name,flags,*args,**kwargs)
        with patch.object(m.os,'open',side_effect=race):
            snapshot=m.DirectorySnapshot(self.work,self.document)
        self.assertTrue(swapped)
        self.assertEqual(snapshot.get(row['asset_id']),self.original[100:612])
        self.assertEqual(snapshot.get(manifest['assets'][1]['asset_id']),self.original[1124:1636])
    def test_selection_is_pure_lazy_and_yields_values(self):
        manifest=self.export();source=copy.deepcopy(self.document)
        source['assets'][1]['kind']='container'
        with patch.object(m,'bounded_at',side_effect=AssertionError('selection performed IO')):
            selection=m.validated_selection(manifest,source)
            self.assertEqual(next(selection),(manifest['assets'][0]['asset_id'],manifest['assets'][0]['file']))
            with self.assertRaisesRegex(ValueError,'^unknown/unsupported source asset$'):next(selection)
        first=next(m.validated_selection(manifest,self.document))
        self.assertIsInstance(first,tuple)
        self.assertTrue(all(isinstance(x,str) for x in first))

    def test_first_file_error_precedes_second_source_error(self):
        manifest=self.export();source=copy.deepcopy(self.document)
        source['assets'][1]['kind']='container'
        (self.work/manifest['assets'][0]['file']).write_bytes(b'')
        calls=[];read=m.bounded_at
        def observed(root,path,limit):
            calls.append(path);return read(root,path,limit)
        with patch.object(m,'bounded_at',side_effect=observed):
            with self.assertRaisesRegex(ValueError,'^empty replacement refused$'):
                m.DirectorySnapshot(self.work,source)
        self.assertEqual(calls,['workspace.json',manifest['assets'][0]['file']])

    def test_missing_first_then_second_validation_no_second_io(self):
        manifest=self.export();source=copy.deepcopy(self.document)
        source['assets'][1]['kind']='container'
        (self.work/manifest['assets'][0]['file']).unlink()
        calls=[];read=m.bounded_at
        def observed(root,path,limit):
            calls.append(path);return read(root,path,limit)
        with patch.object(m,'bounded_at',side_effect=observed):
            with self.assertRaisesRegex(ValueError,'^unknown/unsupported source asset$'):
                m.DirectorySnapshot(self.work,source)
        self.assertEqual(calls,['workspace.json',manifest['assets'][0]['file']])

    def test_all_row_schema_checks_precede_any_payload_io(self):
        manifest=self.export();manifest['assets'][1]['decoded_size']=0
        (self.work/'workspace.json').write_text(json.dumps(manifest))
        calls=[];read=m.bounded_at
        def observed(root,path,limit):
            calls.append(path);return read(root,path,limit)
        with patch.object(m,'bounded_at',side_effect=observed):
            with self.assertRaisesRegex(ValueError,'^invalid integer/bounds$'):
                m.DirectorySnapshot(self.work,self.document)
        self.assertEqual(calls,['workspace.json'])
    def test_validation_body_exact_published_ast(self):
        import ast
        tree=ast.parse(Path(m.__file__).read_text())
        fn=next(x for x in tree.body if isinstance(x,ast.FunctionDef) and x.name=='validated_selection')
        body=fn.body[1:]  # New API docstring is not a validation operation.
        self.assertIsInstance(body[-1],ast.For)
        self.assertIsInstance(body[-1].body[-1].value,ast.Yield)
        body[-1].body=body[-1].body[:-1]  # Only the new tuple handoff is omitted.
        # Inline the exact pure mapping for the original semantic body pin.
        mapping=next(x for x in tree.body if isinstance(x,ast.FunctionDef) and x.name=='source_row')
        class Inline(ast.NodeTransformer):
            def visit_Assign(self,node):
                if (isinstance(node.value,ast.Call) and isinstance(node.value.func,ast.Name)
                        and node.value.func.id=='source_row'):
                    import copy
                    statements=copy.deepcopy(mapping.body[1:-1])
                    statements.append(ast.Assign(targets=node.targets,value=copy.deepcopy(mapping.body[-1].value)))
                    return statements
                return self.generic_visit(node)
        normalized=Inline().visit(ast.Module(body=body,type_ignores=[]))
        value=ast.dump(normalized,include_attributes=False)
        # Published 3be66c8c _load validations before each file read, excluding
        # only the separate payload/digest counters. Original order is retained.
        self.assertEqual(digest(value.encode()),'ba2f2dd88f6e2b4be71c0db91f7765603095477b6b8dc436e1d1f58b6ef24355')
