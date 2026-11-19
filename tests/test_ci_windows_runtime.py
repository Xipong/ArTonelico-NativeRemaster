"""Offline validation of CI artifact exclusions and immutable dependencies."""
import importlib.util
import hashlib
import json
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest import mock
import zipfile
ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('ci_windows_runtime',ROOT/'tools/ci_windows_runtime.py')
ci=importlib.util.module_from_spec(spec);spec.loader.exec_module(ci)
class WindowsRuntimeCI(unittest.TestCase):
    def test_checked_out_native_sources_match_build_inventory(self):
        # Validate the actual checked-out canonical files and staged mirrors.
        # This is source/preflight coverage, not a Windows compile or game run.
        spec=importlib.util.spec_from_file_location('ci_native_source_preflight',ROOT/'tools/build_windows.py')
        assert spec is not None and spec.loader is not None
        builder=importlib.util.module_from_spec(spec);spec.loader.exec_module(builder)
        sources=builder.validate_native_sources(ROOT/'upstream/runtime',ui_text_hooks=True,
            name_text_hooks=True,battle_pointer_hooks=True,texture_label_hooks=True)
        self.assertTrue(sources)

    def test_dependencies(self):
        self.assertEqual(len(ci.DEPS),5)
        for url,sha in ci.DEPS.values():
            self.assertTrue(url.startswith('https://github.com/'))
            self.assertNotIn('/latest/',url)
            self.assertRegex(sha,r'^[a-f0-9]{64}$')
    def test_official_sdl_cmake_filename(self):
        # Verified against the SHA-pinned SDL2 2.32.10 MinGW ZIP, not guessed
        # from CMake's other accepted package configuration naming convention.
        source=(ROOT/'tools/ci_windows_runtime.py').read_text()
        self.assertIn("sdl2-config.cmake",source)
        self.assertNotIn("SDL2Config.cmake",source)
    def test_windows_checkout_preserves_reviewed_bytes(self):
        workflow=(ROOT/'.github/workflows/windows-runtime.yml').read_text()
        self.assertLess(workflow.index('git config --global core.autocrlf false'),workflow.index('uses: actions/checkout@'))
        self.assertLess(workflow.index('git config --global core.eol lf'),workflow.index('uses: actions/checkout@'))
    def test_artifact_allowlist(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d);(root/'ArTonelico.exe').write_bytes(b'MZ')
            self.assertEqual(list(ci.inventory(root)),['ArTonelico.exe'])
            for name in ['boot.elf','disc.at1pak','menu.at1labels','Rodin.otf','game.cpp','libps2game.a','unknown.dll']:
                p=root/name;p.write_bytes(b'private')
                with self.assertRaises(ValueError):ci.inventory(root)
                p.unlink()
    def test_archive_path_guards(self):
        for name in ['../escape','C:/escape','/escape','safe/../../escape']:
            with tempfile.TemporaryDirectory() as d:
                p=Path(d)/'bad.zip'
                with zipfile.ZipFile(p,'w') as z:z.writestr(name,b'x')
                with self.assertRaises(ValueError):ci.unpack(p,Path(d)/'out')
    def test_manual_private_read_only(self):
        workflow=(ROOT/'.github/workflows/windows-runtime.yml').read_text()
        for text in ['workflow_dispatch:','contents: read','github.event.repository.private','persist-credentials: false','retention-days: 7','cancel-in-progress: false']:
            self.assertIn(text,workflow)
        for text in ['pull_request_target:','contents: write','secrets.',' gh release ',' push:']:
            self.assertNotIn(text,workflow)


class SDKCache(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name);self.downloads=[]
        files={
            'llvm':['llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'],
            'cmake':['cmake-3.31.8-windows-x86_64/bin/cmake.exe'],
            'ninja':['ninja.exe'],
            'sdl':['SDL2-2.32.10/x86_64-w64-mingw32/bin/SDL2.dll',
                   'SDL2-2.32.10/x86_64-w64-mingw32/lib/cmake/SDL2/sdl2-config.cmake'],
            'wgpu':['lib/libwgpu_native.a','include/webgpu/webgpu.h'],
        }
        self.deps={}
        for name,members in files.items():
            archive=self.root/(name+'.zip')
            with zipfile.ZipFile(archive,'w') as zipped:
                for member in members:zipped.writestr(member,name.encode())
            self.deps[name]=(str(archive),hashlib.sha256(archive.read_bytes()).hexdigest())
        patch=mock.patch.object(ci,'DEPS',self.deps);patch.start();self.addCleanup(patch.stop)

    def download(self,url,destination):
        self.downloads.append(url);shutil.copyfile(url,destination)

    def test_repeat_build_does_not_download_or_reextract_sdk(self):
        root=self.root/'sdk'
        paths,hit=ci.prepare_dependencies(root,self.download)
        self.assertFalse(hit);self.assertEqual(len(self.downloads),5)
        stamp=paths['cc'].stat().st_mtime_ns
        self.downloads.clear()
        _,hit=ci.prepare_dependencies(root,self.download)
        self.assertTrue(hit);self.assertEqual(self.downloads,[])
        self.assertEqual(paths['cc'].stat().st_mtime_ns,stamp)

    def test_missing_sdk_file_reinstalls_instead_of_using_partial_cache(self):
        root=self.root/'sdk'
        paths,_=ci.prepare_dependencies(root,self.download)
        paths['cc'].unlink();self.downloads.clear()
        _,hit=ci.prepare_dependencies(root,self.download)
        self.assertFalse(hit);self.assertEqual(len(self.downloads),5)
        self.assertTrue(paths['cc'].is_file())

    def test_download_failure_leaves_no_ready_cache_and_can_retry(self):
        root=self.root/'sdk'
        def interrupted(url,destination):
            if len(self.downloads)==2:raise OSError('interrupted')
            self.download(url,destination)
        with self.assertRaises(OSError):ci.prepare_dependencies(root,interrupted)
        self.assertFalse((root/'ready.json').exists())
        _,hit=ci.prepare_dependencies(root,self.download)
        self.assertFalse(hit);self.assertTrue(ci.sdk_complete(root))

    def test_changed_sdk_pins_cannot_hit_previous_install(self):
        root=self.root/'sdk'
        ci.prepare_dependencies(root,self.download)
        old_key=ci.dependency_key();self.downloads.clear()
        archive=self.root/'ninja-new.zip'
        with zipfile.ZipFile(archive,'w') as zipped:zipped.writestr('ninja.exe',b'new compiler tooling')
        self.deps['ninja']=(str(archive),hashlib.sha256(archive.read_bytes()).hexdigest())
        self.assertNotEqual(old_key,ci.dependency_key())
        paths,hit=ci.prepare_dependencies(root,self.download)
        self.assertFalse(hit);self.assertEqual(paths['ninja'].read_bytes(),b'new compiler tooling')

    def test_notice_cache_avoids_fetching_crates_and_omits_private_marker(self):
        calls=[]
        def prepare(path):
            calls.append(path);path.mkdir(parents=True)
            for name in ['LICENSE.MIT.txt','LICENSE.APACHE.txt','NOTICE.txt','source-inventory.txt']:
                (path/name).write_text('verified notice')
            return 23
        first=ci.prepare_notices(self.root/'notices',self.root/'out1',prepare)
        second=ci.prepare_notices(self.root/'notices',self.root/'out2',prepare)
        self.assertEqual(first,(23,False));self.assertEqual(second,(23,True))
        self.assertEqual(len(calls),1)
        self.assertFalse((self.root/'out2/ready.json').exists())
if __name__=='__main__':unittest.main()
