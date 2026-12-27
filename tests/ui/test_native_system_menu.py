"""Actual original AOT vs native System widget preparation; no boot/GPU claim.

AT1_SYSTEM_MENU_GENERATED or the portable runner's AT1_GENERATED points to
raw/text AOT from this repository's translator.
The full original body must match the exact retail profile, not a synthetic
semantic reimplementation. No generated game code or extracted resources are
added to the repository.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest
from native_compilation_fixture import compilation
from native_fixture_build import runtime_core, core_includes
from ui_source_oracle import ui_features

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import native_ui_plan as ui


class NativeSystemMenuTests(unittest.TestCase):
    def test_retail_widget_output_and_scheduler_resume(self):
        elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
        generated = os.environ.get('AT1_SYSTEM_MENU_GENERATED') or os.environ.get('AT1_GENERATED')
        if not generated or not elf.is_file():
            self.skipTest('exact ELF and generated AOT required for real AOT differential')
        profile = ui.load_profile()
        image = profile.validate(elf.read_bytes())
        binding = ui.system_widget_binding(profile, image)
        admitted = compilation('text', raw=generated, elf=elf)
        source = admitted.original['unit_0073.cpp'].decode()
        emitted, _ = ui_features(raw=generated, elf=elf)
        body = source[source.index('L_002CD860:\n'):source.index('L_002CDA3C:\n')]
        proof = profile.menu_evidence['system_menu']['native_widget_prepare']
        self.assertEqual(hashlib.sha256(body.encode()).hexdigest(), proof['aot_sha256'])
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory)
            # The unchanged AOT loop has its own resumable entry. Model unit
            # dispatch here; the C++ harness supplies a controlled preempt
            # callback. Both functions execute the actual body, but production
            # event scheduling, budget refill and thread switching are not run.
            dispatch = ('using namespace ps2;\n'
                        'if ((c.pc & ~kUnwind) == 0x002CD898u) goto L_002CD898;\n')
            native = emitted['unit_0073.cpp'].decode()
            hooked_body = native[native.index('L_002CD860:\n'):native.index('L_002CDA3C:\n')]
            (output / ui.BINDINGS_HEADER).write_bytes(emitted[ui.BINDINGS_HEADER])
            (output / 'system_menu_actual_aot.hpp').write_text(
                '#include "ps2/generated.hpp"\n#include "at1_ui_bindings.hpp"\n'
                'using ps2::ui_binding::at1_system_menu_binding;\n' +
                '\nvoid actual_system_widgets(ps2::Cpu &c) {\n' + dispatch + body + '}\n' +
                '\nvoid hooked_system_widgets(ps2::Cpu &c) {\n' + dispatch + hooked_body + '}\n')
            executable = output / 'native-system-menu'
            command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
                       '-Wall', '-Wextra', '-Werror', '-Wno-unused-label',
                       '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                       '-I' + str(output), '-I' + str(ROOT / 'native'),
                       '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                       '-I' + str(ROOT / 'upstream/runtime/engine/include'),
                       '-I' + str(ROOT / 'upstream/runtime/host'),
                       *('-I' + str(path) for path in core_includes()),
                       str(ROOT / 'tests/ui/native_system_menu_test.cpp'),
                       str(ROOT / 'native/at1_system_menu.cpp'), '-o', str(executable)]
            if os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1':
                command[command.index('-O2')] = '-O1'
                command += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                            '-fno-omit-frame-pointer', '-no-pie']
            build = subprocess.run(command, text=True, capture_output=True, timeout=90)
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            run = subprocess.run([str(executable), str(elf)], text=True, capture_output=True, timeout=120)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            report = json.loads(run.stdout)
            self.assertEqual(report['cases'], 6 * 8 * 3 * 101 * 101 + 5 * 8 * 3 * 3 * 3 + 10)
            self.assertEqual(report['unselected_cases'], 5 * 8 * 3 * 3 * 3 + 5)
            self.assertEqual(report['minimum_budget_cases'], 10)
            self.assertEqual(report['preemption_and_resume_cases'], 3)
            self.assertEqual(report['minimum_selected_budget'], binding['instruction_budget'])
            self.assertEqual(report['minimum_unselected_budget'], binding['instruction_budget'] - 1)
            self.assertTrue(report['full_cpu_and_widgets_equal'])
            self.assertFalse(report['game_launched'])
            self.assertEqual(len(report['component_samples_ns']['aot']), 9)
            self.assertEqual(len(report['component_samples_ns']['native']), 9)
            if report_directory := os.environ.get('AGENT_OUT_DIR'):
                def digest(path):
                    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

                source_paths = [
                    'native/at1_system_menu.hpp', 'native/at1_system_menu.cpp',
                    'native/at1_native_ui.hpp', 'native/at1_text_renderer.hpp',
                    'tests/ui/native_system_menu_test.cpp', 'tests/ui/test_native_system_menu.py',
                    'tools/native_ui_plan.py', 'tools/native_plan.py', 'tools/game_source_bindings.py',
                    'upstream/runtime/runtime/include/ps2/memory.hpp',
                ]
                receipt = {
                    'format': 'at1-system-menu-native-checks-v1', 'status': 'passed',
                    'scope': 'CPU component differential; no game, GPU or visual acceptance',
                    'elf_sha256': digest(elf),
                    'profile': {'id': profile.name, 'sha256': profile.profile_sha256,
                                'path': ui.UI_PROFILE_PATH.relative_to(ROOT).as_posix()},
                    'original_aot': {'unit_sha256': digest(Path(generated) / 'unit_0073.cpp'),
                                     'body_sha256': proof['aot_sha256'],
                                     'source_function_sha256': proof['source_sha256']},
                    'sources': {
                        **{name: digest(ROOT / name) for name in source_paths},
                        **{'upstream/runtime/core/runtime/include/ps2/' + name:
                           digest(runtime_core() / 'runtime/include/ps2' / name)
                           for name in ('cpu.hpp', 'mmi.hpp', 'generated.hpp')},
                    },
                    'harness_sha256': digest(output / 'system_menu_actual_aot.hpp'),
                    'binary_sha256': digest(executable),
                    'compile_command': command,
                    'run_command': [str(executable), str(elf)],
                    'address_and_undefined_sanitizers': os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1',
                    'sanitizer_recovery_disabled': '-fno-sanitize-recover=all' in command,
                    'leak_detection_disabled': 'detect_leaks=0' in os.environ.get('ASAN_OPTIONS', ''),
                    'results': report,
                }
                destination = Path(report_directory) / 'native-system-menu-checks.json'
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.write_text(json.dumps(receipt, indent=2, sort_keys=True) + '\n')
            print(json.dumps(report, sort_keys=True))


if __name__ == '__main__':
    unittest.main()
