"""Filesystem operations preserve contents, handle lifetimes and boundaries."""
import hashlib
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools'))
import asset_filesystem as fs


class FilesystemContract(unittest.TestCase):

    def test_untrusted_paths_cannot_reach_outside_the_opened_directory(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            owned = base / 'owned'; owned.mkdir()
            foreign = base / 'foreign'; foreign.mkdir()
            (foreign / 'data').write_bytes(b'untouched')
            (owned / 'redirect').symlink_to(foreign, target_is_directory=True)
            root = fs.directory_fd(owned)
            try:
                for name in ('../foreign/data', str(foreign / 'data'), 'redirect/data'):
                    with self.subTest(path=name):
                        with self.assertRaises((OSError, ValueError)):
                            fs.regular_at(root, name)
                        with self.assertRaises((OSError, ValueError)):
                            fs.write_new(root, name, b'changed')
                self.assertEqual((foreign / 'data').read_bytes(), b'untouched')
                os.mkfifo(owned / 'fifo')
                with self.assertRaises(ValueError):
                    fs.regular_at(root, 'fifo')
                fs.write_new(root, 'still-usable', b'ok')
                with fs.regular_at(root, 'still-usable') as stream:
                    self.assertEqual(stream.read(), b'ok')
            finally:
                os.close(root)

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
