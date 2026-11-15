"""Portable source-profile/ELF/instrumentation tests using explicitly synthetic data.

These exercise the actual parser and instrumenter. An optional exact-retail test
also inspects the checked-in ELF; neither test claims a running menu/GPU result.
"""
from __future__ import annotations

import copy
from dataclasses import replace
import hashlib
import json
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import game_source_bindings as bindings
import inspect_game_menu as menu
import instrument_ui_text_units as ui


def fixture():
    source = bindings.load_profile()
    data = bytearray(0xa01000)
    data[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<HHI', data, 16, 2, 8, 1)
    struct.pack_into('<I', data, 28, 52)
    struct.pack_into('<HHH', data, 40, 52, 32, 1)
    struct.pack_into('<8I', data, 52, 1, 0x1000, 0x100000, 0x100000, 0xa00000, 0xa01000, 7, 0x1000)

    def write(address, payload):
        offset = address - 0x100000 + 0x1000
        data[offset:offset + len(payload)] = payload

    for hook in source.hooks:
        write(hook.address, struct.pack('<I', hook.word))
    for site in source.menu_evidence['system_menu']['instruction_sites']:
        write(int(site['address'], 16), struct.pack('<I', int(site['word'], 16)))
    write(0x100200, struct.pack('<4I', 0x100800, 4, 0x100810, 5))
    write(0x100800, b'Items\0')
    write(0x100810, b'System\0')
    write(0x100400 + 3 * 48 + 12, struct.pack('<H', 15))
    write(0x100600, struct.pack('<2I', 0x0c040200, 0))
    evidence = copy.deepcopy(source.menu_evidence)
    evidence['label_table'].update(address='0x00100200', rows=2)
    evidence['widget_template']['address'] = '0x00100400'
    evidence['source_spans'] = [{'name': 'synthetic_label_producer', 'unit': '0000',
                                 'begin': '0x00100600', 'end': '0x00100608'}] + [
        span for span in evidence['source_spans'] if span['name'].startswith('system_')]
    evidence['system_menu']['action_id'] = 5
    write(0xa294cc + 4, struct.pack('<I', 0x2bf3ec))
    write(0xa369b8, struct.pack('<6I', 0x2cd490, 0x2cd510, 0x2cd590, 0x2cd610, 0x2cd6c8, 0x2cd780))
    write(0x892f40, struct.pack('<6I', 2, 9, 16, 26, 35, 41))
    write(0x892f58, struct.pack('<6I', 5, 12, 19, 28, 37, 45))
    for i in range(47):
        write(0x42cb70 + i * 48, struct.pack('<I', 0x104000))
    profile = replace(source, name='synthetic-ui-fixture', elf_sha256=hashlib.sha256(data).hexdigest(),
                      profile_sha256='f' * 64, menu_evidence=evidence)
    return data, profile


class SourceBindingTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name)
        self.data, self.profile = fixture()

    def test_real_profile_is_current_instrumenter_authority(self):
        profile = bindings.load_profile()
        self.assertEqual(ui.HOOKS, profile.group('ui'))
        self.assertEqual(ui.PROMPT_HOOKS, profile.group('prompt'))
        self.assertEqual(ui.DELEGATED_COPIES, profile.group('copy'))
        self.assertEqual(ui.DELEGATED_METRICS, profile.group('metric'))
        self.assertEqual(profile.elf_sha256, ui.BINDING['elf_sha256'])
        self.assertEqual(len(profile.hooks), 9)

    def test_exact_elf_and_each_instruction_required(self):
        self.profile.validate(self.data)
        self.data[-1] ^= 1
        with self.assertRaisesRegex(ValueError, 'unsupported actual ELF'):
            self.profile.validate(self.data)
        hook = self.profile.hooks[0]
        struct.pack_into('<I', self.data, 0x1000 + hook.address - 0x100000, 0)
        profile = replace(self.profile, elf_sha256=hashlib.sha256(self.data).hexdigest())
        with self.assertRaisesRegex(ValueError, 'source instruction drift: ui.draw.begin'):
            profile.validate(self.data)

    def test_elf_header_and_load_bounds(self):
        for change in ('short', 'headers', 'machine', 'overflow', 'memory'):
            with self.subTest(change=change):
                data = bytearray(self.data)
                if change == 'short':
                    data = data[:51]
                elif change == 'headers':
                    struct.pack_into('<I', data, 28, len(data) - 4)
                elif change == 'machine':
                    struct.pack_into('<H', data, 18, 62)
                elif change == 'overflow':
                    struct.pack_into('<I', data, 52 + 8, 0xfffffff0)
                else:
                    struct.pack_into('<I', data, 52 + 20, 1)
                with self.assertRaises(ValueError):
                    bindings.ElfImage(data)

    def test_bss_and_ambiguous_virtual_mappings_are_not_source(self):
        image = bindings.ElfImage(self.data)
        self.assertEqual(image.cstring(0x100800), b'Items\0')
        self.assertEqual(image.memory_end, 0xb01000)
        with self.assertRaisesRegex(ValueError, 'exactly one'):
            image.read(0xb00000, 1)  # file end, while still inside memsz/BSS
        struct.pack_into('<H', self.data, 44, 2)
        self.data[84:116] = self.data[52:84]
        image = bindings.ElfImage(self.data)
        with self.assertRaisesRegex(ValueError, 'exactly one'):
            image.read(0x100800, 1)

    def test_unterminated_cstring_and_negative_span_rejected(self):
        image = bindings.ElfImage(self.data)
        with self.assertRaisesRegex(ValueError, 'unterminated'):
            image.cstring(0x100800, 3)
        for address, size in ((-1, 4), (0x100000, 0), (True, 4)):
            with self.assertRaises(ValueError):
                image.read(address, size)
        for limit in (True, 0, 0x02000001):
            with self.assertRaisesRegex(ValueError, 'address limit'):
                bindings.ElfImage(self.data, limit)

    def test_elf_mapping_does_not_follow_later_mutation(self):
        image = bindings.ElfImage(self.data)
        self.data[0x1800] = ord('X')
        self.assertEqual(image.cstring(0x100800), b'Items\0')

    def test_profile_rejects_ambiguous_and_malformed_hooks(self):
        original = json.loads(bindings.UI_PROFILE_PATH.read_text())
        for kind in ('duplicate_name', 'duplicate_address', 'unaligned', 'group', 'aot_newline', 'bool_count'):
            with self.subTest(kind=kind):
                profile = copy.deepcopy(original)
                if kind == 'duplicate_name':
                    profile['hooks'][1]['name'] = profile['hooks'][0]['name']
                elif kind == 'duplicate_address':
                    profile['hooks'][1]['address'] = profile['hooks'][0]['address']
                elif kind == 'unaligned':
                    profile['hooks'][0]['address'] = '0x0013233d'
                elif kind == 'group':
                    profile['hooks'][0]['group'] = 'unrecovered'
                elif kind == 'aot_newline':
                    profile['hooks'][0]['aot_first'] += '\n'
                else:
                    profile['menu_evidence']['label_table']['rows'] = True
                path = self.path / 'profile.json'
                path.write_text(json.dumps(profile))
                with self.assertRaises(ValueError):
                    bindings.load_profile(path)
        path.write_text('{"format":"a", "format":"b"}')
        with self.assertRaisesRegex(ValueError, 'duplicate profile field'):
            bindings.load_profile(path)

    def test_menu_evidence_does_not_invent_integration(self):
        report = menu.inspect(self.data, self.profile)
        self.assertFalse(report['settings_entry_installed'])
        self.assertIn('unresolved', report['status'])
        self.assertEqual([r['text_cp932'] for r in report['main_menu_labels']], ['Items', 'System'])
        self.assertEqual(report['source_spans'][0]['direct_control_transfers'][0]['target'], '0x00100800')
        self.assertEqual(report['unresolved'], self.profile.menu_evidence['unresolved'])
        self.assertEqual(report['system_menu']['rows'], 6)
        self.assertEqual(report['system_menu']['widget_template']['records_before_terminator'], 47)
        self.assertEqual(report['system_menu']['widget_template']['origin'], [179, 52])
        self.assertEqual(report['system_menu']['cancel_result'], 2)

    def test_menu_layout_checks_native_id_and_widget(self):
        for address, value, reason in ((0x100204, 99, 'label IDs'), (0x10049c, 14, 'render type')):
            with self.subTest(reason=reason):
                data = bytearray(self.data)
                struct.pack_into('<I', data, 0x1000 + address - 0x100000, value)
                profile = replace(self.profile, elf_sha256=hashlib.sha256(data).hexdigest())
                with self.assertRaisesRegex(ValueError, reason):
                    menu.inspect(data, profile)

    def test_system_table_and_instruction_drift_rejected(self):
        for address, value, reason in ((0xa294d0, 0x2bf3fc, 'action dispatch'),
                                       (0xa369b8, 0x100000, 'row dispatch'),
                                       (0x892f40, 47, 'highlight index'),
                                       (0x2cd358, 0x24060007, 'System source instruction')):
            with self.subTest(reason=reason):
                data = bytearray(self.data)
                struct.pack_into('<I', data, 0x1000 + address - 0x100000, value)
                profile = replace(self.profile, elf_sha256=hashlib.sha256(data).hexdigest())
                with self.assertRaisesRegex(ValueError, reason):
                    menu.inspect(data, profile)

    def test_actual_retail_menu_binding(self):
        elf = ROOT / 'game-data/boot.elf'
        if not elf.is_file():
            self.skipTest('exact retail ELF unavailable; synthetic tests are not retail acceptance')
        report = menu.inspect(elf.read_bytes())
        self.assertEqual(bindings.ElfImage(elf.read_bytes()).memory_end, 0xd27c6a)
        self.assertEqual(next(row['text_cp932'] for row in report['main_menu_labels']
                              if row['native_id'] == 11), 'システム')
        system = report['system_menu']
        self.assertEqual((system['rows'], system['selected_index_offset'], system['owner_stack_bytes']),
                         (6, 1130, 1600))
        self.assertEqual(system['wrapper'], '0x002cdaa4')
        self.assertEqual(system['functions']['leave'], '0x002cd410')
        self.assertEqual(system['widget_template']['records_before_terminator'], 47)
        self.assertEqual(system['widget_template']['origin'], [179, 52])
        self.assertFalse(report['settings_entry_installed'])

    def make_units(self):
        folder = self.path / 'units'
        folder.mkdir()
        (folder / 'units.hpp').write_text('// explicitly synthetic AOT-shaped fixture\n')
        source = ''
        for hook in self.profile.hooks:
            source += f'L_{hook.address:08X}:\n'
            if hook.group in ('metric', 'copy'):
                source += f'    if (ps2::at1_text::observe(c, 0x{hook.address:08X}u)) return;\n'
            source += '    ' + hook.aot_first + '\n'
        (folder / 'unit_000C.cpp').write_text(source)
        elf = self.path / 'synthetic.elf'
        elf.write_bytes(self.data)
        return folder, elf

    def test_instrumentation_binds_profile_and_preserves_delegated_hooks(self):
        folder, elf = self.make_units()
        snapshot = ui.snapshot(folder, elf, profile=self.profile)
        self.assertEqual(snapshot['profile_sha256'], self.profile.profile_sha256)
        output = self.path / 'instrumented'
        receipt = ui.instrument(folder, output, elf, snapshot, profile=self.profile)
        source = (output / 'unit_000C.cpp').read_text()
        for hook in self.profile.hooks:
            if hook.group in ('metric', 'copy'):
                self.assertEqual(source.count(f'ps2::at1_text::observe(c, 0x{hook.address:08X}u)'), 1)
                self.assertNotIn(f'ps2::at1_ui_text::observe(c, 0x{hook.address:08X}u)', source)
            elif hook.group == 'ui':
                self.assertEqual(source.count(f'ps2::at1_ui_text::observe(c, 0x{hook.address:08X}u)'), 1)
        self.assertEqual(receipt['source_profile']['sha256'], self.profile.profile_sha256)
        inverse = source.replace('#include "at1_input_prompts.hpp"\n', '', 1)
        inverse = inverse.replace('#include "at1_ui_text.hpp"\n', '', 1)
        inverse = re.sub(r'^    if \(ps2::at1_(?:ui_text|input_prompts)::observe[^\n]*\n',
                         '', inverse, flags=re.M)
        self.assertEqual(inverse, (folder / 'unit_000C.cpp').read_text())
        self.assertEqual((output / 'units.hpp').read_bytes(), (folder / 'units.hpp').read_bytes())
        bad = dict(snapshot, profile_sha256='0' * 64)
        with self.assertRaisesRegex(ValueError, 'binding drift'):
            ui.instrument(folder, self.path / 'bad-output', elf, bad, profile=self.profile)
        self.assertFalse((self.path / 'bad-output').exists())

    def test_aot_statement_drift_rejected_before_output_creation(self):
        folder, elf = self.make_units()
        unit = folder / 'unit_000C.cpp'
        unit.write_text(unit.read_text().replace(self.profile.hooks[0].aot_first, 'set32(c.r[29], 0u);'))
        with self.assertRaisesRegex(ValueError, 'instruction/form'):
            ui.instrument(folder, self.path / 'out', elf, ui.snapshot(folder, elf, profile=self.profile),
                          profile=self.profile)
        self.assertFalse((self.path / 'out').exists())

    def test_delegated_metric_must_precede_its_bound_instruction(self):
        folder, elf = self.make_units()
        hook = next(h for h in self.profile.hooks if h.name == 'ui.draw.advance')
        unit = folder / 'unit_000C.cpp'
        marker = f'    if (ps2::at1_text::observe(c, 0x{hook.address:08X}u)) return;\n'
        first = '    ' + hook.aot_first + '\n'
        unit.write_text(unit.read_text().replace(marker + first, first + marker))
        with self.assertRaisesRegex(ValueError, 'observer before original instruction'):
            ui.instrument(folder, self.path / 'out', elf, ui.snapshot(folder, elf, profile=self.profile),
                          profile=self.profile)
        self.assertFalse((self.path / 'out').exists())

    def test_missing_observer_symbol_is_not_an_optional_hook(self):
        folder, elf = self.make_units()
        profile = replace(self.profile, hooks=self.profile.hooks[:-1])
        with self.assertRaisesRegex(ValueError, 'observer contract'):
            ui.snapshot(folder, elf, profile=profile)


if __name__ == '__main__':
    unittest.main()
