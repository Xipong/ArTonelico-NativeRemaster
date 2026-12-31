"""Run the checked System page through actual translated lifecycle/selector consumers.

The scheduler, decorative animations and native renderer are controlled boundaries;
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
from native_compilation_fixture import compilation, emit_features

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import native_ui_plan as ui


def consumer_unit(source, unit, ranges):
    """Retain statements verbatim; trap every excluded fallthrough boundary."""
    chunks = []
    for begin, end in ranges:
        body = source[source.index(f'L_{begin:08X}:\n'):source.index(f'L_{end:08X}:\n')]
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
        source = compilation('text',raw=generated,elf=elf)
        original = source.original
        modes = ('fastboot', 'text', 'ui_text')
        # Admit the production texture-loader continuation while retaining
        # the ordinary source-side chrome oracle and controlled GPU leaves.
        emitted, _ = emit_features(source, elf, modes, stages=(*modes, 'screen'))
        sources = {f'unit_{unit}.cpp': original[f'unit_{unit}.cpp'].decode()
                   for unit in ('0001', '0005', '0006', '0007', '0008', '000C', '000E', '0011', '0012', '0073', '00B5')}
        native_sources = {**sources, **{name: emitted[name].decode()
                                      for name in ('unit_0005.cpp', 'unit_0073.cpp')}}
        spans = {'0001': [],
                 '0006': [(0x118b58, 0x118b98), (0x118fe4, 0x119088)],
                 '0007': [(0x11e2dc, 0x11f540), (0x11fbf0, 0x11fc64), (0x11fdd0, 0x11ff10)],
                 '0005': [(0x114788, 0x1147e8), (0x114a28, 0x114a90),
                          (0x1163b0, 0x116420), (0x116510, 0x116588), (0x116710, 0x116948),
                          (0x116d20, 0x116dec), (0x117154, 0x117164), (0x117164, 0x11724c),
                          (0x11724c, 0x117358), (0x117638, 0x117648),
                          (0x117d6c, 0x117dec), (0x117e5c,0x117e70)],
                 '0008': [(0x120cec, 0x120f24), (0x123b90,0x123f40)],
                 '000C': [(0x131440, 0x131598), (0x131a8c, 0x131b38),
                          (0x132fec, 0x133128)],
                 '00B5': [(0x3d7064, 0x3d71a0), (0x3d7350, 0x3d7508)],
                 '0073': [(0x2cd320, 0x2cdb30)]}
        spans.update({
            '000E': [(0x1396c8, 0x139750)],
            '0011': [(0x144de0, 0x144e98), (0x146108, 0x146188)],
            '0012': [(0x148894, 0x148a24), (0x149470, 0x1495f8), (0x148628, 0x148740)],
        })
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            (output / ui.BINDINGS_HEADER).write_bytes(emitted[ui.BINDINGS_HEADER])
            header = ('#include "ps2/generated.hpp"\n#include "at1_ui_bindings.hpp"\n'
                      'using ps2::ui_binding::at1_system_menu_binding;\n'
                      'using ps2::ui_binding::at1_system_page_binding;\n')
            # Japanese PC captions use the original ink with no translated
            # font provider; the legacy classifier remains an isolated control.
            header += '\nnamespace ps2::at1_text { bool observe(Cpu &, std::uint32_t) { return false; } }\n'
            header += '''namespace ps2::at1_ui_text {
std::span<const std::uint8_t> direct_layout_target(std::uint32_t) {
    throw std::runtime_error("unexpected illustrated Help target in System fixture");
}
bool has_illustrated_help_plan(std::uint32_t) {
    throw std::runtime_error("unexpected illustrated Help plan in System fixture");
}
bool help_measure_admitted(std::uint32_t) {
    throw std::runtime_error("unexpected illustrated Help measure in System fixture");
}
}\n'''
            header += '\nnamespace gen {\nusing namespace ps2;\nconstexpr unsigned kMaxDepth = 192;\n'
            unit_ids = set()
            for unit, ranges in spans.items():
                for begin, end in ranges:
                    text = native_sources[f'unit_{unit}.cpp']
                    body = text[text.index(f'L_{begin:08X}:\n'):text.index(f'L_{end:08X}:\n')]
                    unit_ids.update(re.findall(r'unit_([0-9A-F]{4})\(', body))
            header += 'void fixture_external(Cpu &, unsigned, unsigned, unsigned);\n'
            for unit in sorted(unit_ids | spans.keys()):
                header += f'void unit_{unit}(Cpu &, std::uint32_t, std::uint32_t);\n'
            for unit in sorted(unit_ids - spans.keys()):
                header += f'void unit_{unit}(Cpu &c, std::uint32_t e, std::uint32_t d) {{ fixture_external(c, 0x{unit}u, e, d); }}\n'
            for unit, ranges in spans.items():
                header += consumer_unit(native_sources[f'unit_{unit}.cpp'], unit, ranges)
            header += '}\n'
            # Independent original preparation for the root paint oracle. It
            # writes only a test-owned copy of the untouched retail template.
            header += '\nnamespace retail_prepare { using namespace ps2; using gen::fixture_external; constexpr unsigned kMaxDepth=192;\n'
            header += consumer_unit(sources['unit_0073.cpp'],'0073',[(0x2cd860,0x2cda3c)])
            header += '}\n'
            (output / 'system_page_consumers.hpp').write_text(header)
            binary = output / 'system-page'
            command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
                       '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-attributes',
                       '-I' + str(output), '-I' + str(ROOT / 'native'),
                       '-I' + str(ROOT / 'upstream/runtime/runtime/include'), '-I' + str(ROOT / 'upstream/runtime/core/runtime/include'),
                       '-I' + str(ROOT / 'upstream/runtime/engine/include'), '-I' + str(ROOT / 'upstream/runtime/core/engine/include'),
                       '-I' + str(ROOT / 'upstream/runtime/runtime/src'), '-I' + str(ROOT / 'upstream/runtime/core/runtime/src'),
                       '-I' + str(ROOT / 'upstream/runtime/core/engine/vulkan/include'),
                       '-I' + str(ROOT / 'upstream/runtime/host'), '-I' + str(ROOT / 'upstream/runtime/core/host'),
                       str(ROOT / 'tests/native_system_page_test.cpp'), str(ROOT / 'native/at1_system_menu.cpp'),
                       str(ROOT / 'native/at1_widescreen.cpp'),
                       '-o', str(binary)]
            if os.name == 'nt':
                command += [str(ROOT / 'native/at1_font_raster.cpp'), '-lgdi32', '-Wl,--stack,16777216']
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
            self.assertGreater(result['retail_chrome_records'], 60 * result['retail_chrome_lists'])
            self.assertGreaterEqual(result['wide_child_canvases'], 2)
            self.assertEqual(result['japanese_views'], 6)
            self.assertGreaterEqual(result['japanese_native_canvases'], 6)
            self.assertGreater(result['native_canvases'], 30)
            self.assertGreater(result['resumed_pc_captions'], 0)
            self.assertTrue(result['original_font_unchanged'])

            self.assertFalse(result['game_launched'])
            if destination := os.environ.get('AGENT_OUT_DIR'):
                paths = ('native/at1_system_menu.cpp', 'native/at1_system_menu.hpp', 'native/at1_native_ui.hpp',
                         'native/at1_text_renderer.hpp', 'native/at1_pc_settings_scene.hpp',
                         'upstream/runtime/runtime/include/at1_pc_settings_render.hpp',
                         'native/at1_battle_numbers_source.hpp', 'native/at1_widescreen.cpp',
                         'native/at1_pc_settings_model.hpp', 'native/at1_pc_settings_text.hpp', 'native/at1_settings_types.hpp',
                         'tests/native_system_page_test.cpp', 'tests/test_native_system_page.py',
                         'tools/native_ui_plan.py', 'tools/native_plan.py', 'tools/game_source_bindings.py')
                report = {'status': 'passed', 'results': result, 'compile_command': command,
                          'run_command': run_command, 'profile_sha256': profile.profile_sha256,
                          'sources': {p: hashlib.sha256((ROOT / p).read_bytes()).hexdigest() for p in paths},
                          'aot_units': {p: hashlib.sha256(s.encode()).hexdigest() for p, s in sources.items()},
                          'harness_sha256': hashlib.sha256(header.encode()).hexdigest()}
                Path(destination, 'native-system-page-checks.json').write_text(json.dumps(report, indent=2) + '\n')
            print(run.stdout)


if __name__ == '__main__':
    unittest.main()

