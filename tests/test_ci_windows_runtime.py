"""Offline validation of CI artifact exclusions and immutable dependencies."""
import importlib.util
from pathlib import Path
import tempfile
import unittest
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
        self.assertIn("sdl/'lib/cmake/SDL2/sdl2-config.cmake'",source)
        self.assertNotIn("sdl/'lib/cmake/SDL2/SDL2Config.cmake'",source)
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
if __name__=='__main__':unittest.main()
