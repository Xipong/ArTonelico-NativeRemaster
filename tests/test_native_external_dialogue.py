"""Focused actual-Core copied-UI service witnesses. No game or RPK hashing.

Run via agent-storage; retains receipt.json and per-case results when requested.
Controlled allocator/CPU boundary; Windows additionally uses the actual private
TTF/GDI backend. The actual IM08/SP copied-UI row is an ordinary acceptance test,
not xfail: a refusal is the material bug this test is intended to expose.
"""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import unittest
from retail_test_inputs import private_path

PROJECT = Path(__file__).resolve().parents[1]
from native_ui_text_build import ui_text_sources
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
UI = PROJECT / 'localization/ru-opening/basic-ui.at1ui'
STORY = PROJECT / 'localization/ru-opening/opening.at1ru'
FONT = PROJECT / 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf'
CXX = os.environ.get('CXX') or shutil.which('c++')
INCLUDES = (PROJECT / 'upstream/runtime/runtime/include', PROJECT / 'upstream/runtime/core/runtime/include')
sys.path.insert(0, str(PROJECT/'tools'))
from windows_toolchain import DEFAULT_CXX, windows_env, winpath
from export_native_text_edits import read_events, PACKAGE_HEADER
WCXX = Path(os.environ.get('WINDOWS_CXX') or DEFAULT_CXX)


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def command(args, **kw):
    return subprocess.run(list(map(str, args)), capture_output=True, text=True,
                          encoding='utf-8', errors='replace', timeout=240, **kw)


class ExternalDialogueTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if ELF is None or not ELF.is_file():
            raise unittest.SkipTest('retail AT1_ELF or AT1_PRIVATE_ROOT required')
        if not CXX:
            raise unittest.SkipTest('existing C++20 compiler or CXX required')
        if 'AGENT_OUT_DIR' not in os.environ:
            raise RuntimeError('run through agent-storage')
        cls.out = Path(os.environ['AGENT_OUT_DIR']) / 'external-dialogue'
        cls.out.mkdir()
        cls.sources = [PROJECT / p for p in (
            'native/at1_text_overlay.cpp', 'native/at1_text_overlay.hpp', 'native/at1_text_heap.hpp',
            'native/at1_text_flow.hpp',
            'upstream/runtime/core/runtime/include/ps2/file_bytes.hpp',
            'upstream/runtime/core/runtime/include/ps2/text_flow.hpp', 'upstream/runtime/core/runtime/include/ps2/text_flow_ru.hpp',
            'upstream/runtime/core/runtime/include/ps2/utf8.hpp', 'upstream/runtime/core/runtime/include/ps2/font_raster.hpp',
            'upstream/runtime/core/runtime/include/ps2/font_gdi.hpp',
            'native/at1_ui_text.cpp', 'native/at1_ui_text.hpp', 'native/at1_name_text.cpp', 'native/at1_name_text.hpp', 'native/at1_story_controls.cpp',
            'native/at1_story_controls.hpp', 'native/at1_font_raster.cpp', 'native/at1_font_raster.hpp',
            'tests/native_external_dialogue_test.cpp', 'tests/test_native_external_dialogue.py',
            'tests/native_text_overlay_test.cpp')]
        cls.sources.extend(sorted((PROJECT / 'native/ui/text').glob('*.[ch]pp')))
        cls.sources.append(PROJECT / 'tests/native_ui_text_build.py')
        cls.before = {str(p.relative_to(PROJECT)): digest(p) for p in cls.sources}
        cls.inputs = {str(p): digest(p) for p in (ELF, UI, FONT, STORY)}
        cls.receipt = {'format': 'at1-external-dialogue-focused-v1', 'source_sha256': cls.before,
                       'input_sha256': cls.inputs, 'cases': [], 'builds': [],
                       'scope': 'actual Core and actual ELF/UI rows; controlled allocator/CPU; actual Windows GDI when available',
                       'not_verified': ['game launch', 'GS/renderer/cropping', 'UI caller/source-generation authentication owned by separate worker',
                                        'real allocator internals (existing independent kernel gate)']}
        if cls.inputs[str(ELF)] != '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15':
            raise AssertionError('actual ELF drift')
        if cls.inputs[str(UI)] != '06bff585a53811804ddf48f031dafc9a9d25f8195d5a5631a9e15de93c2590a6':
            raise AssertionError('canonical UI payload drift')
        cls.backends = {}
        support = [PROJECT / 'native' / n for n in ('at1_font_raster.cpp', 'at1_name_text.cpp', 'at1_story_controls.cpp')]
        sources = [PROJECT / 'tests/native_external_dialogue_test.cpp', *support, *ui_text_sources(PROJECT)]
        cls.exe = cls.out / 'external-dialogue'
        result = command([CXX, '-std=c++20', '-O1', '-g0', '-Wall', '-Wextra', '-I'+str(PROJECT/'native'), *('-I'+str(path) for path in INCLUDES), *sources, '-o', cls.exe])
        cls.receipt['builds'].append({'backend': 'linux-controlled', 'exit': result.returncode, 'stderr': result.stderr[-6000:]})
        if result.returncode:
            cls.save_receipt()
            raise AssertionError(result.stdout + result.stderr)
        cls.backends['linux-controlled'] = (cls.exe, [ELF, UI, 'controlled'], None)
        cls.oldexe = cls.out / 'old-evd-contracts'
        result = command([CXX, '-std=c++20', '-O1', '-g0', '-I'+str(PROJECT/'native'), *('-I'+str(path) for path in INCLUDES), PROJECT / 'tests/native_text_overlay_test.cpp',
                          *support, *ui_text_sources(PROJECT), '-o', cls.oldexe])
        if result.returncode:
            raise AssertionError(result.stdout + result.stderr)
        # Actual retained Event/1 EVD, no source archive reads/whole-RPK digest.
        story = STORY.read_bytes()
        if story[:8] != b'AT1RU04\0' or story[-32:] != hashlib.sha256(story[:-32]).digest():
            raise AssertionError('story package header/footer')
        count = PACKAGE_HEADER.unpack_from(story)[-1]
        events, _ = read_events(memoryview(story)[:-32], PACKAGE_HEADER.size, count)
        cls.evd = cls.out / 'event1.evd'
        cls.evd.write_bytes(events[1][0])
        if not cls.evd.is_file():
            raise AssertionError('retained Event/1 EVD missing')
        if WCXX.is_file() and os.environ.get('EXTERNAL_DIALOGUE_SKIP_WINDOWS') != '1':
            exe = cls.out / 'external-dialogue.exe'
            env = windows_env(cls.out)
            result = command([WCXX, '-std=c++20', '-O1', '-g0', '-static', '-Wall', '-Wextra', '-Wno-deprecated-declarations',
                              '-I'+winpath(PROJECT/'native'), *('-I'+winpath(path) for path in INCLUDES), *[winpath(p) for p in sources], '-lgdi32', '-lbcrypt', '-o', winpath(exe)], env=env)
            cls.receipt['builds'].append({'backend': 'windows-gdi', 'exit': result.returncode, 'stderr': result.stderr[-6000:]})
            if result.returncode:
                cls.save_receipt()
                raise AssertionError(result.stdout + result.stderr)
            exe.chmod(0o700)
            cls.backends['windows-gdi'] = (exe, [winpath(ELF), winpath(UI), 'gdi', winpath(FONT)], env)
        cls.save_receipt()

    @classmethod
    def save_receipt(cls):
        (cls.out / 'receipt.json').write_text(json.dumps(cls.receipt, ensure_ascii=False, indent=2)+'\n')

    @classmethod
    def tearDownClass(cls):
        cls.receipt['sources_stable'] = cls.before == {str(p.relative_to(PROJECT)): digest(p) for p in cls.sources}
        cls.receipt['inputs_preserved'] = cls.inputs == {str(p): digest(p) for p in (ELF, UI, FONT, STORY)}
        cls.save_receipt()
        if not cls.receipt['sources_stable'] or not cls.receipt['inputs_preserved']:
            raise AssertionError('inputs changed during focused gate; diagnostic receipt is not stable-tree acceptance')

    def run_case(self, case, backend):
        exe, args, env = self.backends[backend]
        result = command([exe, case, *args], env=env)
        text = result.stdout + result.stderr
        (self.out / f'{backend}-{case}.txt').write_text(text)
        self.receipt['cases'].append({'case': case, 'backend': backend, 'exit': result.returncode, 'output': text,
                                      'exe_sha256': digest(exe)})
        self.save_receipt()
        self.assertEqual(result.returncode, 0, text)

    def test_positive_five_slots_and_metric_abi(self):
        for backend in self.backends:
            with self.subTest(backend=backend):
                self.run_case('positive', backend)

    def test_negative_fail_closed_and_fatal_boundary(self):
        for backend in self.backends:
            with self.subTest(backend=backend):
                self.run_case('negative', backend)

    def test_actual_icon_and_spacing_copied_ui_row_is_admitted(self):
        for backend in self.backends:
            with self.subTest(backend=backend):
                self.run_case('icons', backend)

    def test_copied_pc_save_status_omits_console_wordmark(self):
        for backend in self.backends:
            with self.subTest(backend=backend):
                self.run_case('save-status', backend)

    def test_old_evd_proportional_contract_unchanged(self):
        result = command([self.oldexe, 'contracts-prop', ELF, self.evd])
        (self.out / 'old-evd.txt').write_text(result.stdout + result.stderr)
        self.receipt['cases'].append({'case': 'old-evd-proportional', 'backend': 'linux-controlled',
                                      'exit': result.returncode, 'output': result.stdout + result.stderr})
        self.save_receipt()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == '__main__':
    unittest.main()
