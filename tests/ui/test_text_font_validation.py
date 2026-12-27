"""Portable exact-domain regression for production story/UI font validation."""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(PROJECT / 'tests'))
from native_ui_text_build import ui_text_sources


class TextFontValidationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cxx = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        if not cxx:
            raise unittest.SkipTest('requires a C++20 compiler for the native runtime headers')
        cls.folder = tempfile.TemporaryDirectory(prefix='at1-font-validation-', dir=os.environ.get('AGENT_OUT_DIR'))
        cls.addClassCleanup(cls.folder.cleanup)
        cls.exe = Path(cls.folder.name) / 'font-validation'
        subprocess.run([cxx, '-std=c++20', '-O2', '-g0', '-ffunction-sections', '-fdata-sections',
                        '-I', str(PROJECT/'native'),
                        '-I', str(PROJECT/'upstream/runtime/runtime/include'), '-I', str(PROJECT/'upstream/runtime/core/runtime/include'),
                        str(PROJECT/'tests/ui/text_font_validation_cpu.cpp'), *ui_text_sources(PROJECT),
                        str(PROJECT/'native/at1_story_controls.cpp'),
                        str(PROJECT/'native/at1_font_raster.cpp'),
                        '-Wl,--gc-sections', '-o', str(cls.exe)], check=True, timeout=180)

    def run_fixture(self, *args):
        result = subprocess.run([str(self.exe), *map(str,args)], capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout

    def test_exact_alphabet_and_protected_text_survive_indexing(self):
        result = self.run_fixture()
        self.assertIn('FONT_VALIDATION exact_65536=PASS owned_collisions=PASS', result)
        self.assertIn('mixed_text=PASS controls=PASS reset=PASS', result)

    def test_retail_campaign_ui_admission(self):
        elf_path = Path(os.environ.get('AT1_ELF', PROJECT/'game-data/boot.elf'))
        if not elf_path.is_file():
            self.skipTest('requires the pinned retail ELF for full campaign UI admission')
        sys.path.insert(0, str(PROJECT/'tools'))
        import compile_campaign_targets as campaign
        import compile_native_text_overlay as story
        import compile_native_ui_text as ui
        elf = elf_path.read_bytes()
        authored = story.load_json(PROJECT/'localization/ru-campaign/ui.targets.json')
        observed_report = []
        catalog = campaign.ui_catalog(elf, authored, observed_report=observed_report)
        payload, report = ui.compile_package(elf, catalog)
        package = Path(self.folder.name)/'campaign.at1ui'
        package.write_bytes(payload)
        result = self.run_fixture(elf_path, package)
        self.assertIn(f"RETAIL_UI targets={report['count']} exact_65536=PASS", result)


if __name__ == '__main__':
    unittest.main()
