"""Exact extraction and borrowed-directory/owned-stream contracts."""
import ast
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools'))
import asset_filesystem as fs
import asset_directory as consumer

PINS={
'directory_fd':'575b186b2e75e23b842e8c98f148a86b8b424889ce23a552709dc4c1dbe90954',
'parent_fd':'9d4f114a3317eb402bf74cc7852d02c0431d8d9e93f516e77fec25084f5e125d',
'regular_at':'6cd16c233a2dcafcd0d53c9602cfac7913ddb0c45d81eeb799176c0c0b72ec54',
'rename_new':'f54239914159e7a420b8959e56dc8e0ea42b1922efc6c161f762259add2bd7c7',
'write_new':'92d7a8dd5607877a54113cc6f4f2cfa141d939aa13c884bf7277ac5e1f5436f4'}

class FilesystemContract(unittest.TestCase):
    def test_published_functions_exact(self):
        tree=ast.parse(Path(fs.__file__).read_text())
        actual={n.name:hashlib.sha256(ast.dump(n,include_attributes=False).encode()).hexdigest()
                for n in tree.body if isinstance(n,ast.FunctionDef)}
        self.assertEqual(actual,PINS)
        for name in PINS:self.assertIs(getattr(consumer,name),getattr(fs,name))

    def test_root_borrowed_and_stream_owned(self):
        with tempfile.TemporaryDirectory() as d:
            root=fs.directory_fd(d)
            try:
                fs.write_new(root,'nested/data.bin',b'abc')
                with fs.regular_at(root,'nested/data.bin') as stream:
                    owned=stream.fileno();self.assertEqual(stream.read(),b'abc')
                    os.fstat(root)
                with self.assertRaises(OSError):os.fstat(owned)
                os.fstat(root)
                with self.assertRaises(FileExistsError):fs.write_new(root,'nested/data.bin',b'other')
                os.fstat(root)
                self.assertEqual(Path(d,'nested/data.bin').read_bytes(),b'abc')
            finally:os.close(root)

    def test_no_clobber_and_symlink_error(self):
        with tempfile.TemporaryDirectory() as d:
            root=fs.directory_fd(d)
            try:
                fs.write_new(root,'one',b'1');fs.write_new(root,'two',b'2')
                with self.assertRaises(FileExistsError):fs.rename_new(root,'one','two')
                self.assertEqual(Path(d,'one').read_bytes(),b'1')
                self.assertEqual(Path(d,'two').read_bytes(),b'2')
                Path(d,'link').symlink_to('one')
                with self.assertRaisesRegex(ValueError,'^symlink/non-directory path refused$'):
                    fs.regular_at(root,'link')
                os.fstat(root)
            finally:os.close(root)

    def test_platform_boundary(self):
        with patch.object(fs.sys,'platform','win32'):
            with self.assertRaisesRegex(ValueError,'^secure importer currently requires Linux/WSL$'):
                fs.directory_fd('.')
    def test_source_export_delivers_sibling(self):
        import importlib.util
        tools=Path(__file__).resolve().parents[2]/'tools'
        spec=importlib.util.spec_from_file_location('filesystem_package_port',tools/'package_port.py')
        package=importlib.util.module_from_spec(spec);spec.loader.exec_module(package)
        with tempfile.TemporaryDirectory() as d:
            root=Path(d);(root/'tools').mkdir()
            for name in ('asset_directory.py','asset_filesystem.py','artonelico_resources.py'):
                (root/'tools'/name).write_bytes((tools/name).read_bytes())
            payload=package.Payload();package.add_project_sources(payload,root)
            for name in ('asset_directory.py','asset_filesystem.py','artonelico_resources.py'):
                self.assertIn('tools/'+name,payload.files)
                self.assertEqual(payload.inventory['tools/'+name]['sha256'],hashlib.sha256((tools/name).read_bytes()).hexdigest())
