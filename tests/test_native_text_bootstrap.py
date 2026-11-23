"""Installed and callback RPK bootstrap with controlled source/core endpoints.

Run under agent-storage. CXX and PS2_RUNTIME_PORT can select existing toolchains/
headers. AT1_BOOTSTRAP_SANITIZE=1 enables ASan/UBSan for the same contracts.
"""
from __future__ import annotations

import os
import json
from pathlib import Path
import shutil
import subprocess
import unittest

PROJECT = Path(__file__).resolve().parents[1]
WORKSPACE = Path('/home/xipong/agent-work-main')
RUNTIME = Path(os.environ.get('PS2_RUNTIME_PORT', PROJECT / 'upstream/runtime'))
CXX = os.environ.get('CXX', str(WORKSPACE / 'toolchains/clang-18.1.3/bin/clang++'))

CORE_LIFECYCLE_PROBE = r'''
// Actual Core report/barrier; controlled optional-owner state, no guest execution.
#include "at1_text_overlay.cpp"
#include "at1_name_text.hpp"
#include <iostream>
namespace {
bool ui_cold = false, name_cold = false;
int ui_reports = 0, name_reports = 0;
}
namespace ps2 {
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("unexpected report memory read"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected report memory read"); }
}
namespace ps2::at1_ui_text {
bool state_requires_cold_boot() { return ui_cold; }
void report() { ++ui_reports; }
}
namespace ps2::at1_name_text {
bool state_requires_cold_boot() { return name_cold; }
void report() { ++name_reports; }
}
int main() {
    for (unsigned mask = 0; mask < 8; ++mask) {
        ps2::at1_text::cold_only = bool(mask & 1);
        ui_cold = bool(mask & 2); name_cold = bool(mask & 4);
        if (ps2::at1_text::state_requires_cold_boot() != (mask != 0)) {
            std::cerr << "cold barrier missed owner mask=" << mask << '\n'; return 1;
        }
    }
    ps2::at1_text::report();
    if (ui_reports != 1 || name_reports != 1) {
        std::cerr << "report did not delegate exactly once to UI and names\n"; return 1;
    }
    std::cout << "core lifecycle PASS; 8 barrier states + UI/name report callbacks\n";
}
'''


def command(args, **kwargs):
    result = subprocess.run([str(arg) for arg in args], text=True, capture_output=True, timeout=120, **kwargs)
    if result.returncode:
        raise AssertionError(f'exit={result.returncode}: {args}\n{result.stdout}\n{result.stderr}')
    return result


class NativeTextBootstrapTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('use agent-storage run (isolated artifacts required)')
        out = Path(os.environ['AGENT_OUT_DIR']) / 'native-text-bootstrap'
        out.mkdir()
        cls.exe = out / 'bootstrap-test'
        cls.out = out
        cls.fonts = out / 'assets/fonts/profiles.json'
        cls.fonts.parent.mkdir(parents=True)
        shutil.copy2(PROJECT / 'assets/fonts/profiles.json', cls.fonts)
        # Execute the actual public-host call for installed data. Callback
        # cases call the adapter directly: the native host no longer boots ISO.
        host = (RUNTIME / 'host/main.cpp').read_text()
        marker = 'ps2::at1_text::configure_from_environment('
        start = host.index(marker); cursor = start + len(marker); depth = 1
        while depth:
            depth += (host[cursor] == '(') - (host[cursor] == ')')
            cursor += 1
        call = host[start:cursor]
        wrapper = out / 'actual-host-text-call.hpp'
        wrapper.write_text('#include "at1_text_bootstrap.hpp"\n#include "ps2/disc.hpp"\n'
            'inline bool actual_host_text_bootstrap(const std::string &program, bool from_disc, '
            'std::span<const std::uint8_t> boot, std::string &text_error) {\n'
            ' [[maybe_unused]] const auto loaded_bytes = boot;\n'
            ' [[maybe_unused]] const auto disc_elf = from_disc ? boot : std::span<const std::uint8_t>{};\n'
            ' if (from_disc) return ps2::at1_text::configure_from_environment(program, true, boot, text_error);\n'
            ' return ' + call + ';\n}\n')
        flags = ['-fsanitize=address,undefined', '-fno-omit-frame-pointer'] if os.environ.get('AT1_BOOTSTRAP_SANITIZE') == '1' else []
        command([CXX, '-std=c++20', '-O1', '-g0', '-Wall', '-Wextra', '-Werror', *flags,
                 '-I' + str(PROJECT / 'native'), '-I' + str(RUNTIME / 'runtime/include'), '-include', wrapper,
                 PROJECT / 'tests/native_text_bootstrap_test.cpp', PROJECT / 'native/at1_text_bootstrap.cpp',
                 '-o', cls.exe])
        cls.cwd = out / 'unrelated cwd'
        cls.cwd.mkdir()

    def cases(self, *names):
        for name in names:
            with self.subTest(case=name):
                self.assertIn(name + ' PASS', command([self.exe, name], cwd=self.cwd).stdout)

    def test_disabled_stays_inert(self):
        self.cases('inert')

    def test_bundled_data_host_uses_actual_loaded_elf_and_open_rpk_for_core_ui_names(self):
        self.cases('native-data', 'native-data-source-ignored')

    def test_bundled_data_host_preserves_elf_rpk_and_reader_refusals(self):
        self.cases('native-data-wrong-elf', 'native-data-missing-rpk', 'native-data-read-failure')

    def test_iso_only_actual_elf_and_bounded_unaligned_rpk_ranges(self):
        self.cases('iso')

    def test_iso_does_not_consult_extracted_source(self):
        self.cases('source-ignored')

    def test_ui_and_names_use_same_actual_source_after_core(self):
        self.cases('ui-iso', 'ui-legacy')

    def test_ui_and_names_share_observe_mode_and_font(self):
        self.cases('ui-observe-iso', 'ui-observe-legacy', 'ui-font-override')

    def test_ui_or_name_refusal_stops_bootstrap_without_retry(self):
        self.cases('ui-refusal-iso', 'ui-refusal-legacy', 'name-refusal-iso', 'name-refusal-legacy', 'ui-core-refusal')

    def test_core_report_and_cold_gate_include_names(self):
        source = self.out / 'core-lifecycle.cpp'
        source.write_text(CORE_LIFECYCLE_PROBE)
        exe = self.out / 'core-lifecycle'
        command([CXX, '-std=c++20', '-O1', '-g0', '-ffunction-sections', '-fdata-sections',
                 '-I' + str(PROJECT / 'native'), '-I' + str(RUNTIME / 'runtime/include'),
                 source, '-Wl,--gc-sections', '-o', exe])
        self.assertIn('core lifecycle PASS', command([exe]).stdout)

    def test_modes_and_bundled_font_profiles(self):
        self.cases('observe-serif', 'font-profile')

    def test_catalog_edit_and_bad_catalog_reach_bootstrap(self):
        original = self.fonts.read_bytes()
        try:
            edited = json.loads(original)
            edited['profiles'][0]['baseline_from_tile_top_px'] = 18
            self.fonts.write_text(json.dumps(edited), encoding='utf-8')
            self.cases('changed-profile')
            for field, value in (('id', edited['profiles'][1]['id']), ('weight', True),
                                 ('file', 'assets/fonts/../outside.ttf'), ('italic', True)):
                invalid = json.loads(original)
                invalid['profiles'][0][field] = value
                self.fonts.write_text(json.dumps(invalid), encoding='utf-8')
                self.cases('bad-catalog')
            invalid = json.loads(original)
            invalid['default_profile'] = 'not-present'
            self.fonts.write_text(json.dumps(invalid), encoding='utf-8')
            self.cases('bad-catalog')
            self.fonts.write_bytes(b'{')
            self.cases('bad-catalog', 'inert')
            self.fonts.unlink()
            self.cases('bad-catalog', 'inert')
        finally:
            self.fonts.write_bytes(original)

    def test_absolute_utf8_font_override(self):
        self.cases('font-override')

    def test_actual_elf_rejected_before_source_reads(self):
        self.cases('wrong-elf', 'empty-elf')

    def test_open_disc_required(self):
        self.cases('closed-disc')

    def test_rpk_must_be_nonempty_regular_file(self):
        self.cases('missing-rpk', 'directory-rpk', 'empty-rpk')

    def test_rpk_extent_bounds(self):
        self.cases('outside-disc', 'overflow-extent', 'last-sector')

    def test_disc_read_failure_propagates_without_fallback(self):
        self.cases('read-failure')

    def test_core_binding_refusal_propagates_without_fallback(self):
        self.cases('core-refusal')

    def test_explicit_legacy_direct_elf_source(self):
        self.cases('legacy', 'legacy-no-source')

    def test_explicit_settings_guards(self):
        self.cases('relative-package', 'bad-mode', 'bad-proportional', 'bad-profile', 'relative-font')


if __name__ == '__main__':
    unittest.main(verbosity=2)
