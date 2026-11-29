"""Run the checked System page through actual translated lifecycle/selector consumers.

The scheduler, decorative animations and GS submission are controlled boundaries;
System wrapper/init/enter/update/draw/leave, selector, widget-list/type-15 style,
font initialization, glyph classifier, FontList lookup and bitmap cache copy
are real source-bound generated statements. No game/GPU acceptance is claimed.
"""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_ui_text_units as ui


def consumer_unit(source, unit, ranges, hooked=False, profile=None):
    """Retain statements verbatim; trap every excluded fallthrough boundary."""
    if unit == '0005':
        # This isolated Japanese System fixture does not link the RU package
        # reader. The separate Help fixture executes the type-15 Help hook.
        source = ui.instrument_native_list(source, help_layout=False)
    chunks = []
    for begin, end in ranges:
        body = source[source.index(f'L_{begin:08X}:\n'):source.index(f'L_{end:08X}:\n')]
        if hooked:
            body = ui.instrument_page(body, profile)
        chunks.append(body + '    throw std::runtime_error("removed source fallthrough");\n')
    body = ''.join(chunks)
    labels = set(re.findall(r'^L_([0-9A-F]{8}):', body, re.M))
    cases = [(int(entry), target) for entry, target in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});', source)
             if target in labels]
    table = re.search(r'const std::uint16_t entries_' + unit + r'\[4096\] = \{.*?\n\};', source, re.S).group()
    missing = set(re.findall(r'goto L_([0-9A-F]{8})', body)) - labels
    traps = ''.join(f'L_{pc}: throw std::runtime_error("removed source branch {pc}");\n' for pc in sorted(missing))
    return (table + f'\nvoid unit_{unit}(Cpu &c, std::uint32_t entry, std::uint32_t depth) {{\n'
            'dispatch_entry:\n    switch (entry) {\n' +
            ''.join(f'    case {entry}u: goto L_{pc};\n' for entry, pc in cases) +
            f'    default: fixture_external(c, 0x{unit}u, entry, depth); return;\n    }}\n' + body + traps + '}\n')


class NativeSystemPageTests(unittest.TestCase):
    def test_actual_system_selector_widget_lifecycle(self):
        self.check_actual_system(volume_only=False)

    def test_actual_system_volume_producer(self):
        self.check_actual_system(volume_only=True)

    def check_actual_system(self, *, volume_only):
        elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
        generated = os.environ.get('AT1_SYSTEM_MENU_GENERATED')
        if not generated or not elf.is_file():
            self.skipTest('exact ELF and AT1_SYSTEM_MENU_GENERATED required for real consumers')
        profile = ui.load_profile()
        image = profile.validate(elf.read_bytes())
        widget = ui.system_widget_binding(profile, image)
        page = ui.system_page_binding(profile, image)
        sources = {f'unit_{unit}.cpp': (Path(generated) / f'unit_{unit}.cpp').read_text()
                   for unit in ('0001', '0005', '0006', '0007', '0008', '000C', '000E', '0011', '0012', '0073', '00B5')}
        ui.validate_page_aot(profile, sources)
        # The widget runtime attachment/enter and selector are contiguous real
        # consumers. Their complete source digest is checked separately below.
        spans = {'0001': [(0x10694c, 0x106a0c)],
                 '0006': [(0x119060, 0x119088)],
                 '0007': [(0x11e2dc, 0x11f540), (0x11fbf0, 0x11fc64), (0x11fdd0, 0x11ff10)],
                 '0005': [(0x1163b0, 0x116420), (0x116510, 0x116588),
                          (0x116d20, 0x116dec), (0x117154, 0x117164), (0x117164, 0x11724c)],
                 '0008': [(0x120cec, 0x120f24)],
                 '000C': [(0x131440, 0x131598), (0x131a8c, 0x131b38),
                          (0x132fec, 0x133128)],
                 '00B5': [(0x3d7064, 0x3d71a0), (0x3d7350, 0x3d7508)],
                 '0073': [(0x2cd320, 0x2cdb30)]}
        # Additional original font/libc bodies, pinned independently of this
        # fixture's authored text. Only the optional production glyph guard is
        # removed for hash comparison so both raw and text-stage AOT are valid.
        font_pins = {
            ('000C', 0x131440, 0x131598): '807199d642950fd22b7a6663ff04e51ff52f8325d6854a63dad4fa374dd62c98',
            ('000C', 0x131a8c, 0x131b38): 'd089f0d881c83cdb62993cb44931497155ae53b32b7e9fefd41efa4af57556bd',
            ('000C', 0x132fec, 0x133128): 'fa6f36489a7c868e34f6cea97fe4ff62c93e724719c41653e55b43efec448dc6',
            ('00B5', 0x3d7064, 0x3d71a0): '5ef2cf891b5f28b518012fd8e29562a154100ebc755ab287a6a22f5a0bbca138',
            ('00B5', 0x3d7350, 0x3d7508): '530415004fa586c04018cf07440db4aa5c39360c5dc60bf3d2f788c2ff370c6c',
        }
        # Keep the original confirm/update -> settings -> group RPC and ADX
        # handle-volume producers intact. The fixture observes their payloads.
        audio_pins = {
            ('000E', 0x1396c8, 0x139750): '530a187d7dd3f6841d61773c890d4d908cfeba7802735cf588b58fff526472b5',
            ('0011', 0x144de0, 0x144e98): 'a5ff8ade7b5f9902360af61c383eed1fd3123faaf09025916ebd5ac82c285b75',
            ('0011', 0x146108, 0x146188): 'bc09332e155e43e4cd79d7107d6784e39d0cbe217e5bd1e2189772e41077d465',
            ('0012', 0x148894, 0x148a24): 'cd574ed1f9734d7d78a3e5eeccc2ab65e1c05c2bdf7dccdf9a53a5892090734d',
            ('0012', 0x149470, 0x1495f8): '1faf1c13a6ea18c1c437396fb9f1c12b1511822bd4e0bcaa589b4331c62cf52b',
            ('0012', 0x148628, 0x148740): 'f0a2d5dda7a390e085746ce9e53e0942669c98913095e8ac32bdcc9ecfad0f87',
        }
        for unit, begin, end in audio_pins:
            spans.setdefault(unit, []).append((begin, end))
        for (unit, begin, end), digest in (font_pins | audio_pins).items():
            text = sources[f'unit_{unit}.cpp']
            body = text[text.index(f'L_{begin:08X}:\n'):text.index(f'L_{end:08X}:\n')]
            body = body.replace('    if (ps2::at1_text::observe(c, 0x00131440u)) return;\n', '')
            self.assertEqual(hashlib.sha256(body.encode()).hexdigest(), digest)
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            header = ui.system_widget_prefix(widget) + ui.system_page_prefix(page)
            # Japanese PC captions use the original ink with no translated
            # font provider; the legacy classifier remains an isolated control.
            header += '\nnamespace ps2::at1_text { bool observe(Cpu &, std::uint32_t) { return false; } }\n'
            helpers = (ROOT / 'upstream/runtime/runtime/include/ps2/generated.hpp').read_text()
            set32 = re.search(r'^inline void set32\([^\n]+\n', helpers, re.M)
            compare = re.search(r'^inline void fpu_compare\(.*?^}\n', helpers, re.M | re.S)
            assert set32 is not None and compare is not None
            header += '\nnamespace ps2 {\n' + set32.group() + compare.group() + '}\n'
            header += '\nnamespace gen {\nusing namespace ps2;\nconstexpr unsigned kMaxDepth = 192;\n'
            unit_ids = set()
            for unit, ranges in spans.items():
                for begin, end in ranges:
                    text = sources[f'unit_{unit}.cpp']
                    body = text[text.index(f'L_{begin:08X}:\n'):text.index(f'L_{end:08X}:\n')]
                    unit_ids.update(re.findall(r'unit_([0-9A-F]{4})\(', body))
            header += 'void fixture_external(Cpu &, unsigned, unsigned, unsigned);\n'
            header += 'void dispatch(Cpu &, unsigned, unsigned);\n'
            for unit in sorted(unit_ids | spans.keys()):
                header += f'void unit_{unit}(Cpu &, std::uint32_t, std::uint32_t);\n'
            for unit in sorted(unit_ids - spans.keys()):
                header += f'void unit_{unit}(Cpu &c, std::uint32_t e, std::uint32_t d) {{ fixture_external(c, 0x{unit}u, e, d); }}\n'
            for unit, ranges in spans.items():
                header += consumer_unit(sources[f'unit_{unit}.cpp'], unit, ranges, unit == '0073', profile)
            header += '}\n'
            (output / 'system_page_consumers.hpp').write_text(header)
            binary = output / 'system-page'
            command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
                       '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-attributes',
                       '-I' + str(output), '-I' + str(ROOT / 'native'),
                       '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                       '-I' + str(ROOT / 'upstream/runtime/host'),
                       str(ROOT / 'tests/native_system_page_test.cpp'), str(ROOT / 'native/at1_system_menu.cpp'),
                       str(ROOT / 'native/at1_widescreen.cpp'),
                       '-o', str(binary)]
            if os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1':
                command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                            '-fno-omit-frame-pointer', '-no-pie']
            build = subprocess.run(command, text=True, capture_output=True, timeout=90)
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            run_command = [str(binary), str(elf), str(output / 'player-settings.ini')]
            if volume_only:
                run_command.append('--volume-only')
            run = subprocess.run(run_command, text=True, capture_output=True, timeout=60)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            if volume_only:
                self.assertEqual(run.stdout, 'Original BGM and SE dispatch independently to the synth RPC and active ADX handle\n')
                return
            result = json.loads(run.stdout)
            self.assertTrue(result['original_stack_restored'])
            self.assertTrue(result['original_template_unchanged'])
            self.assertTrue(result['actual_selector_and_widget_consumers'])
            self.assertGreater(result['retail_chrome_lists'], 30)
            self.assertEqual(result['retail_chrome_records'], 19 * result['retail_chrome_lists'])
            self.assertGreaterEqual(result['wide_child_canvases'], 2)
            self.assertEqual(result['japanese_views'], 7)
            self.assertGreaterEqual(result['japanese_native_canvases'], 7)
            self.assertGreater(result['hidden_text_markers'], 30)
            self.assertTrue(result['original_font_unchanged'])

            self.assertFalse(result['game_launched'])
            if destination := os.environ.get('AGENT_OUT_DIR'):
                paths = ('native/at1_system_menu.cpp', 'native/at1_system_menu.hpp', 'native/at1_native_ui.hpp',
                         'native/at1_text_renderer.hpp',
                         'native/at1_battle_numbers_source.hpp', 'native/at1_widescreen.cpp',
                         'native/at1_pc_settings_model.hpp', 'native/at1_pc_settings_text.hpp',
                         'tests/native_system_page_test.cpp', 'tests/test_native_system_page.py',
                         'tools/instrument_ui_text_units.py', 'tools/game_source_bindings.py')
                report = {'status': 'passed', 'results': result, 'compile_command': command,
                          'run_command': run_command, 'profile_sha256': profile.profile_sha256,
                          'sources': {p: hashlib.sha256((ROOT / p).read_bytes()).hexdigest() for p in paths},
                          'aot_units': {p: hashlib.sha256(s.encode()).hexdigest() for p, s in sources.items()},
                          'harness_sha256': hashlib.sha256(header.encode()).hexdigest()}
                Path(destination, 'native-system-page-checks.json').write_text(json.dumps(report, indent=2) + '\n')
            print(run.stdout)


    def test_actual_ui_transform_preserves_original_consumers(self):
        elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
        generated = os.environ.get('AT1_SYSTEM_MENU_GENERATED')
        if not generated or not elf.is_file():
            self.skipTest('exact ELF and text-stage generated directory required')
        folder = Path(generated)
        raw_before = ui.inventory(folder)
        profile = ui.load_profile()
        with tempfile.TemporaryDirectory() as directory:
            # Portable --aot supplies fresh RAW output; the historical standalone
            # fixture supplies text-stage output. Run the actual prerequisite
            # transform only for raw input, never synthesize/relax UI guards.
            metric_source = (folder / 'unit_000C.cpp').read_text()
            markers = [f'if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;'
                       for pc in profile.group('metric')]
            if not any(marker in metric_source for marker in markers):
                import instrument_text_units as text_stage
                staged = Path(directory) / 'text-stage'
                text_stage.instrument(folder, staged, elf, text_stage.snapshot(folder, elf))
                folder = staged
            before = ui.snapshot(folder, elf)
            output = Path(directory) / 'ui'
            receipt = ui.instrument(folder, output, elf, before)
            self.assertEqual(ui.inventory(Path(generated)), raw_before)
            self.assertEqual(ui.inventory(folder), before['files'])
            changed = {p for p, digest in receipt['files'].items() if digest != before['files'][p]}
            self.assertEqual(changed, {'unit_0005.cpp', 'unit_000C.cpp', 'unit_0026.cpp', 'unit_0027.cpp',
                                       'unit_006E.cpp', 'unit_0073.cpp', 'unit_0076.cpp', 'unit_0085.cpp',
                                       ui.CRAFTING_HEADING_UNIT})
            # The shared immutable text owner also observes the three pinned
            # crafting-heading formatter lifetimes. Removing only those exact
            # insertions must recover the complete original source unit.
            crafting = (output / ui.CRAFTING_HEADING_UNIT).read_text()
            crafting = crafting.removeprefix('#include "at1_ui_text.hpp"\n')
            for _, _, _, capture, _, retire in ui.CRAFTING_HEADINGS:
                for hook in (f' ps2::at1_ui_text::observe(c, 0x{capture:08X}u);',
                             f'    ps2::at1_ui_text::observe(c, 0x{retire:08X}u);\n'):
                    self.assertEqual(crafting.count(hook), 1)
                    crafting = crafting.replace(hook, '', 1)
            self.assertEqual(crafting, (folder / ui.CRAFTING_HEADING_UNIT).read_text())
            original = (output / 'unit_0073.cpp').read_text()
            original = original.removeprefix(ui.system_widget_prefix(receipt['system_widgets']['binding']))
            original = original.removeprefix(ui.system_page_prefix(receipt['system_page']['binding']))
            for call in ui.page_insertions(profile).values():
                self.assertEqual(original.count(call), 1)
                original = original.replace(call, '', 1)
            original = original.replace('ps2::at1_system_menu::release_page(c, at1_system_page_binding); ', '', 1)
            original = original.replace('    if (ps2::at1_system_menu::prepare(c, at1_system_menu_binding)) return;\n', '', 1)
            original = ui.page_mouse_reads(original, inverse=True)
            self.assertEqual(original, (folder / 'unit_0073.cpp').read_text())
            original_list = (output / 'unit_0005.cpp').read_text().removeprefix('#include "at1_system_menu.hpp"\n')
            original_list = original_list.removeprefix(ui.system_page_prefix(receipt['system_page']['binding']))
            self.assertEqual(ui.native_list_original(original_list), (folder / 'unit_0005.cpp').read_text())


if __name__ == '__main__':
    unittest.main()

