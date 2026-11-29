"""Synthetic ELF/parser checks and exact-retail UI instrumenter integration.

Full-body guards require real translated inputs. Exercise those with the retail
ELF and the text-stage predecessor, never a substitute digest or a mocked guard.
No running game or GPU is implied.
"""
from __future__ import annotations

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))


import copy
from dataclasses import replace
import hashlib
import json
import os
import re
import shutil
import struct
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import game_source_bindings as bindings
import inspect_game_menu as menu
import instrument_ui_text_units as ui

RETAIL_ELF = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))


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
        elf = RETAIL_ELF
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

    def test_missing_observer_symbol_is_not_an_optional_hook(self):
        profile = replace(self.profile, hooks=self.profile.hooks[:-1])
        with self.assertRaisesRegex(ValueError, 'observer contract'):
            ui.snapshot(self.path, self.path / 'unused.elf', profile=profile)


class RetailInstrumentationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not RETAIL_ELF.is_file():
            raise unittest.SkipTest('exact retail ELF unavailable for source-pinned instrumentation')
        import instrument_text_units as text

        cls.profile = bindings.load_profile()
        cls.image = cls.profile.validate(RETAIL_ELF.read_bytes())
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        root = Path(tmp.name)
        if generated := os.environ.get('AT1_GENERATED'):
            raw = Path(generated)
        else:
            # Standalone invocation uses the same seed discovery and translator as --aot.
            from run_portable import generate_aot
            compiler = shutil.which(os.environ.get('CXX', 'c++'))
            if not compiler:
                raise RuntimeError('C++ compiler or AT1_GENERATED required for the exact AOT fixture')
            receipt = generate_aot(root / 'aot', compiler, RETAIL_ELF)
            if receipt['status'] != 'passed':
                raise RuntimeError(receipt['error'])
            raw = root / 'aot/generated-raw'

        # Stage only the units read by these two production transforms; keep
        # their actual instruction bodies, dispatch tables and delegated hooks.
        subset = root / 'raw'
        subset.mkdir()
        units = {span['unit'] for span in cls.profile.menu_evidence['source_spans']}
        units.add('0008')  # nine-slice meter consumer
        units.add('0085')  # recipe message producer
        units.add(Path(ui.CRAFTING_HEADING_UNIT).stem.removeprefix('unit_'))
        units.add(Path(ui.ATTACK_CAPTION_UNIT).stem.removeprefix('unit_'))
        for pins in (ui.ITEM_NAMES_AOT, ui.DIALOGUE_AOT, ui.HELP_AOT, ui.PICKUP_PINS, ui.BATTLE_NUMBER_AOT):
            units.update(unit for unit, *_ in pins)
        units.update(f'{(pc - 0x100000) // 0x4000:04X}' for pc in text.HOOKS)
        for name in ['units.hpp', *(f'unit_{unit}.cpp' for unit in sorted(units))]:
            shutil.copyfile(raw / name, subset / name)
        cls.predecessor = root / 'text'
        text.instrument(subset, cls.predecessor, RETAIL_ELF, text.snapshot(subset, RETAIL_ELF))

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        self.folder = self.path / 'units'
        shutil.copytree(self.predecessor, self.folder)

    def change_unit(self, name, old, new):
        path = self.folder / name
        before = path.read_text()
        self.assertEqual(before.count(old), 1, old)
        path.write_text(before.replace(old, new))

    def changed_elf(self, address):
        data = bytearray(self.image.data)
        data[self.image.offset(address, 1)] ^= 1
        elf = self.path / 'mutated.elf'
        elf.write_bytes(data)
        # Admit the changed file identity only; all inner source pins stay retail.
        return elf, replace(self.profile, elf_sha256=hashlib.sha256(data).hexdigest())

    def test_instrumentation_binds_profile_and_preserves_delegated_hooks(self):
        snapshot = ui.snapshot(self.folder, RETAIL_ELF)
        self.assertEqual(snapshot['profile_sha256'], self.profile.profile_sha256)
        output = self.path / 'instrumented'
        receipt = ui.instrument(self.folder, output, RETAIL_ELF, snapshot)
        self.assertEqual(receipt['source_profile']['sha256'], self.profile.profile_sha256)
        owners = {p.name: p.read_text() for p in output.glob('unit_*.cpp')}
        for hook in self.profile.hooks:
            with self.subTest(hook=hook.name):
                pc = f'0x{hook.address:08X}u'
                prefix = 'ps2::at1_ui_text::observe(c, ' + pc + ')'
                count = sum(source.count(prefix) for source in owners.values())
                if hook.group in ('metric', 'copy'):
                    self.assertEqual(count, 0)
                    delegated = f'ps2::at1_text::observe(c, {pc})'
                    self.assertEqual(sum(source.count(delegated) for source in owners.values()), 1)
                elif hook.group == 'ui':
                    self.assertEqual(count, 1)
        inverse = ui.inverse_text_layout(owners['unit_000C.cpp'])
        inverse = ui.inverse_menu_draw(inverse, ui.menu_draw_prefix(self.profile, self.image, receipt['system_widgets']['binding']))
        inverse = inverse.replace('#include "at1_input_prompts.hpp"\n', '', 1)
        inverse = inverse.replace('#include "at1_ui_text.hpp"\n', '', 1)
        inverse = re.sub(r'^    if \(ps2::at1_(?:ui_text|input_prompts)::observe[^\n]*\n',
                         '', inverse, flags=re.M)
        self.assertEqual(inverse, (self.folder / 'unit_000C.cpp').read_text())
        self.assertEqual((output / 'units.hpp').read_bytes(), (self.folder / 'units.hpp').read_bytes())
        system = receipt['system_widgets']
        original = owners[system['unit']].removeprefix(ui.system_widget_prefix(system['binding']))
        page_prefix = ui.system_page_prefix(receipt['system_page']['binding'])
        original = ui.page_mouse_reads(original.removeprefix(page_prefix), inverse=True)
        for call in ui.page_insertions(self.profile).values():
            original = original.replace(call, '', 1)
        original = original.replace('ps2::at1_system_menu::release_page(c, at1_system_page_binding); ', '', 1)
        original = original.replace('    if (ps2::at1_system_menu::prepare(c, at1_system_menu_binding)) return;\n', '', 1)
        self.assertEqual(original, (self.folder / system['unit']).read_text())
        self.assertEqual(system['entry'], '002CD860')
        native_list = owners['unit_0005.cpp'].removeprefix('#include "at1_system_menu.hpp"\n' + page_prefix)
        self.assertEqual(ui.native_list_original(native_list), (self.folder / 'unit_0005.cpp').read_text())
        bad = dict(snapshot, profile_sha256='0' * 64)
        with self.assertRaisesRegex(ValueError, 'binding drift'):
            ui.instrument(self.folder, self.path / 'bad-output', RETAIL_ELF, bad)
        self.assertFalse((self.path / 'bad-output').exists())

    def test_native_list_flush_and_resume_dispatch_drift_is_refused(self):
        sources = {p.name: p.read_text() for p in self.folder.glob('unit_*.cpp')}
        for unit, entry, pc in (('0001', 259, 0x10694c), ('0005', 137, 0x1163e4)):
            with self.subTest(unit=unit):
                name = f'unit_{unit}.cpp'
                case = f'case {entry}u: goto L_{pc:08X};'
                self.assertEqual(sources[name].count(case), 1)
                tampered = sources[name].replace(case, f'case {entry + 1}u: goto L_{pc:08X};')
                with self.assertRaisesRegex(ValueError, 'flush/resume AOT dispatch drift'):
                    ui.validate_page_aot(self.profile, {**sources, name: tampered})

    def assert_instrument_refused(self, reason=None):
        snapshot = ui.snapshot(self.folder, RETAIL_ELF)
        output = self.path / 'refused'
        rejection = self.assertRaises(ValueError) if reason is None else self.assertRaisesRegex(ValueError, reason)
        with rejection:
            ui.instrument(self.folder, output, RETAIL_ELF, snapshot)
        self.assertFalse(output.exists())

    def test_aot_statement_drift_rejected_before_output_creation(self):
        hook = next(h for h in self.profile.hooks if h.name == 'ui.draw.begin')
        label = f'L_{hook.address:08X}:\n'
        self.change_unit('unit_000C.cpp', label + '    ' + hook.aot_first, label + '    set32(c.r[29], 0u);')
        self.assert_instrument_refused('instruction/form')

    def test_delegated_metric_must_precede_its_bound_instruction(self):
        hook = next(h for h in self.profile.hooks if h.name == 'ui.draw.advance')
        marker = f'    if (ps2::at1_text::observe(c, 0x{hook.address:08X}u)) return;\n'
        first = '    ' + hook.aot_first + '\n'
        self.change_unit('unit_000C.cpp', marker + first, first + marker)
        self.assert_instrument_refused('observer before original instruction')

    def test_system_complete_aot_and_source_body_drift_refused(self):
        label = 'L_002CD860:\n'
        self.change_unit('unit_0073.cpp', label, label + '    /* changed body */\n')
        self.assert_instrument_refused('complete AOT body drift')
        elf, profile = self.changed_elf(0x2cd960)
        with self.assertRaisesRegex(ValueError, 'source body drift'):
            ui.snapshot(self.folder, elf, profile=profile)

    def test_page_complete_consumers_and_text_template_fail_closed(self):
        label = 'L_0011E7AC:\n'
        self.change_unit('unit_0007.cpp', label, label + '    /* changed consumer */\n')
        self.assert_instrument_refused('PC page complete AOT body drift')
        widget = self.profile.menu_evidence['widget_template']
        text_address = int(widget['address'], 16) + widget['index'] * widget['stride']
        for address, reason in ((0x11e6d8, 'complete source body drift'),
                                (text_address, 'original text widget drift'),
                                (0x2d3d44, 'Title Options source caller/frame drift')):
            with self.subTest(address=address):
                elf, profile = self.changed_elf(address)
                with self.assertRaisesRegex(ValueError, reason):
                    ui.snapshot(self.folder, elf, profile=profile)

    def test_meter_complete_aot_body_drift_refused(self):
        label = 'L_00116D20:\n'
        self.change_unit('unit_0005.cpp', label, label + '    /* changed meter */\n')
        # A complete unit owner may reject before the narrower meter pin.
        # Either must refuse the changed body before publishing any output.
        self.assert_instrument_refused()


if __name__ == '__main__':
    unittest.main()
