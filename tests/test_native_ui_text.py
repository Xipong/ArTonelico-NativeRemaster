"""Source-bound UI/compiler and real AOT CPU observers. Run through agent-storage.

CPU/RAM, font advances, cache residency and packet buffer are controlled. Native
text/menu/name/control instruction bodies execute unchanged, with unknown edges
trapping. This is not a booted game, actual GDI/font upload, or GS acceptance.
"""
from __future__ import annotations
import copy
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest
from retail_test_inputs import private_path
from aot_slices import block, dispatch_source, external_stubs, unit_source
from native_compilation_fixture import compilation, compile_until, assert_raw_mutations_rejected
from ui_source_oracle import write_ui_text_fixture

PROJECT = Path(__file__).resolve().parents[1]
from native_ui_text_build import ui_text_sources
sys.path.insert(0, str(PROJECT/'tools'))
import compile_native_ui_text as comp
import native_ui_plan as ins
from ui_retail_ranges import ITEM_NAMES_AOT
import compile_native_text_overlay as story


from export_native_text_edits import story_rows

ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
CATALOG = private_path('localization/ru-opening/delivery/basic-ui-ru.source-bound.json', 'AT1_UI_SOURCE_CATALOG')
CANONICAL_UI = PROJECT/'localization/ru-opening/basic-ui.at1ui'
CANONICAL_UI_SHA256 = '0c63d4fcd3976a06fdccbe827e4576c78cf15e863c00c03312b3d9c03b26ab8c'
SYSTEM_UI_EDITS = PROJECT/'config/ru-system-ui-edits.json'
WORKBOOK_UI_SHA256 = 'ae26b10c8e7a14a1ed1d0455a112f19d50d963eb3a4efe80d5932febf6b9a43e'
GENERATED = private_path('generated/retail-2f0a3fe2-port-ipu1', 'AT1_GENERATED')
RUNTIME = PROJECT/'upstream/runtime/runtime/include'


def command(args, **kwargs):
    p = subprocess.run(list(map(str,args)), capture_output=True, text=True, timeout=180, **kwargs)
    if p.returncode:
        raise AssertionError(f'{args}\n{p.returncode}\n{p.stdout}\n{p.stderr}')
    return p


def make_slices(folder, output, *, elf_path=ELF, choices=False):
    # Every included instruction is from the actual staged AOT. Unknown
    # callees throw; there are no native-consumer success stubs.
    spans = {
        '000C': [(0x130adc,0x131a8c),(0x131a8c,0x132e54),(0x132fec,0x133ad0)],
        '0003': [(0x10d908,0x10d980),(0x10e5ec,0x10e79c),(0x10ecbc,0x10ed04)],
        '0005': [(0x114ccc,0x114f44),(0x116510,0x116588),(0x117164,0x117358),(0x117638,0x117648)],
        '0006': [(0x118fe4,0x119060)],
        '0007': [(0x11e0ec,0x11e2dc),(0x11e830,0x11efbc)],
        '0004': [(0x1138b4,0x113900)],
        '000F': [(0x13e864,0x13e918),(0x13f2ac,0x13f2f4)],
        '0010': [(0x142ca8,0x142d04),(0x142d70,0x142e30)],
        '0021': [(0x185120,0x185170)],
        '006F': [(0x2bf1b4,0x2bf218),(0x2bf688,0x2bf694)],
        '0070': [(0x2c06fc,0x2c0764),(0x2c189c,0x2c1928)],
        '0086': [(0x31ad94,0x31ada8)],
        '00B5': [(0x3d6f50,0x3d71a0),(0x3d7350,0x3d7508)],
    }
    if choices:
        # Capture the EVD menu after it has stored every row and the anchor.
        spans['0022'] = [(0x18bdd0, 0x18c000)]
        spans['0023'] = [(0x18c000, 0x18c008)]
        spans['006F'].append((0x2beb0c, 0x2bec40))
        spans['0007'].extend([(0x11e6d4, 0x11e7ac), (0x11f3d0, 0x11f540)])
        spans['000F'].insert(0, (0x13d268, 0x13d27c))
    parts = ['#include "at1_ui_text.hpp"\n#include "at1_input_prompts.hpp"\n#include "at1_text_layout.hpp"\n#include "at1_help_layout.hpp"\n#include "units.hpp"\n#include <stdexcept>\n']
    ins.PROFILE.validate(elf_path.read_bytes())
    parts.append('#include "at1_ui_bindings.hpp"\n')
    parts.append('#include "at1_dialogue_pointer.hpp"\n')
    parts.append('namespace gen { using namespace ps2; void fixture_dialogue_packet(Cpu &);\n'
                 'void fixture_balloon_return(Cpu &c,unsigned pc) { '
                 '::at1::dialogue_scene::leave(c.r[29].w[0],c.r[16].w[0],c.r[17].w[0],pc==0x13e8c0); }\n')
    units = {}
    sources = {unit: (folder/f'unit_{unit}.cpp').read_text() for unit in spans}
    receipt = {}
    for unit, ranges in spans.items():
        src = sources[unit]
        body = ''
        for lo, hi in ranges:
            raw = block(src, lo, hi if hi & 0x3fff else None)
            receipt[f'{unit}:{lo:08x}-{hi:08x}'] = hashlib.sha256(raw.encode()).hexdigest()
            raw = raw.replace('L_00131C90:\n', 'L_00131C90:\n    fixture_dialogue_packet(c);\n', 1)
            raw = raw.replace('ps2::at1_dialogue_pointer::session().finish_balloon(', 'fixture_balloon_return(')
            body += raw
            if unit in ('0004', '0005', '0006', '0070') or lo == 0x13e864:
                body += f'L_{hi:08X}: throw std::runtime_error("omitted UI text fallthrough {hi:08X}");\n'
        if unit == '0023':
            body += 'L_0018C008: c.pc = 0x1fff000; return;\n'
        if unit == '006F':
            body += 'L_002BF218: throw std::runtime_error("EXPECTED menu producer boundary 2bf218");\n'
            body += 'L_002BF694: throw std::runtime_error("EXPECTED field card return 2bf694");\n'
        if unit == '000F':
            body += 'L_0013F2F4: throw std::runtime_error("EXPECTED copied UI measure boundary 13f2f4");\n'
        if unit == '0070':
            # Stock calls into the continuation beyond the bounded producer
            # after publishing the name and color. Stop at that real call.
            body += 'L_002C039C: c.pc = 0x2c039c; return;\n'
        if unit == '0010':
            # Fixture starts with a cleared list and controls scroll. Bound the
            # three ancillary clear/chrome/scroll calls, not the factory stores.
            for target, continuation in ((0x142158,0x142dbc),(0x1428b0,0x142dfc),(0x1427a8,0x142e04)):
                body += (f'L_{target:08X}: if (c.r[31].w[0] != 0x{continuation:x}) '
                         'throw std::runtime_error("unexpected inventory factory auxiliary call"); '
                         'c.pc = c.r[31].w[0]; return;\n')
        units[unit] = unit_source(src, unit, body)
    parts.extend(units.values())
    parts += [external_stubs(units, provided={'0001'}),
              'void fixture_menu_flush(Cpu &, unsigned);\n'
              'void unit_0001(Cpu &c,std::uint32_t e,std::uint32_t){fixture_menu_flush(c,e);}\n',
              '}\nnamespace ps2 {',
              dispatch_source(sources, signature='void dispatch(Cpu &c,std::uint32_t,std::uint32_t depth)'), '}\n']
    output.write_text(''.join(parts))
    return receipt


def compile_nemo_probe(exe):
    command([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1', '-w',
             '-ffunction-sections', '-fdata-sections', '-DUI_TEST_NEMO_LABELS',
             '-I', PROJECT/'native', '-I', RUNTIME, PROJECT/'tests/native_ui_text_test.cpp', *ui_text_sources(PROJECT),
             PROJECT/'native/at1_font_raster.cpp', PROJECT/'native/at1_story_controls.cpp',
             '-Wl,--gc-sections', '-o', exe])


class PackagedUILabelTests(unittest.TestCase):
    def test_packaged_nemo_label_and_original_guest_text(self):
        elf = ELF or PROJECT/'game-data/boot.elf'
        if ELF is None and not elf.is_file():
            self.skipTest('set AT1_ELF to the Japanese retail executable')
        package_path = Path(os.environ.get('AT1_UI_PACKAGE', CANONICAL_UI))
        if 'AT1_UI_PACKAGE' not in os.environ and not package_path.is_file():
            self.skipTest('set AT1_UI_PACKAGE to the packaged Russian UI')
        pairs = comp.font_pairs(elf.read_bytes())
        target = comp.lower('Немо — город-аэропорт', pairs).hex()
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work)/'nemo-ui-probe'
            compile_nemo_probe(exe)
            for package, text in ((package_path, target), ('-', '')):
                with self.subTest(package=package):
                    self.assertIn('PASS Nemo native entry', command([exe, elf, package, text]).stdout)


class EnlargedStaticUICapacityTests(unittest.TestCase):
    def test_synthesis_rows_pass_the_legacy_boundary_but_keep_budget_guards(self):
        elf_path = ELF or PROJECT/'game-data/boot.elf'
        if not elf_path.is_file():
            self.skipTest('set AT1_ELF to the Japanese retail executable')
        cxx = os.environ.get('CXX') or shutil.which('clang++')
        if not cxx:
            self.skipTest('requires Clang C++20 for the native runtime headers')
        from compile_campaign_targets import ui_catalog
        elf = elf_path.read_bytes()
        authored = comp.load_json(PROJECT/'localization/ru-campaign/ui.targets.json')
        catalog = ui_catalog(elf, authored)
        # Keep the number boundaries stable if the published campaign grows.
        # The added fixture rows come from real 24-byte synthesis/naming records,
        # never guessed C-string starts. Ж is a test glyph, not a translation.
        previous_max = 8192
        records = [{**row, 'ru': row['ru'].replace('\u00a0',' ')}
                   for row in catalog['records'][:previous_max-1]]
        records.sort(key=lambda row: int(row['offset_hex'],16), reverse=True)
        seen = {row['id'] for row in records}
        for cell in range(0x7b005c, 0x7bc3d4+1, 24):
            if len(records) >= previous_max+1:
                break
            address, = struct.unpack_from('<I', elf, cell)
            off = address - 0xff000
            if not 0x9429c0 <= off <= 0x9604c0:
                continue
            key = f'SLPS_256.04:ui/cstr/{off:08x}'
            if key in seen:
                continue
            end = elf.find(b'\0', off, off+4096)
            if end <= off:
                continue
            raw = elf[off:end]
            # Real rows with only double-byte CP932 glyphs are enough for
            # this capacity fixture; no exemption for unchecked UI controls.
            if len(raw)%2 or any(not(0x81 <= b <= 0x9f or 0xe0 <= b <= 0xfc) for b in raw[::2]):
                continue
            try:
                ja = raw.decode('cp932')
            except UnicodeDecodeError:
                continue
            records.append(dict(id=key, offset_hex=f'0x{off:08x}',
                                source_hex=(raw+b'\0').hex(), ja=ja, ru='Ж'))
            seen.add(key)
        self.assertEqual(len(records), previous_max+1)
        with tempfile.TemporaryDirectory(prefix='at1-synthesis-capacity-', dir=os.environ.get('AGENT_OUT_DIR')) as folder:
            out = Path(folder)
            exe = out/'probe'
            command([*shlex.split(cxx), '-std=c++20','-O1','-w','-ffunction-sections','-fdata-sections',
                     '-DUI_TEST_CAPACITY','-I',PROJECT/'native','-I',RUNTIME,
                     PROJECT/'tests/native_ui_text_test.cpp', *ui_text_sources(PROJECT),
                     *(PROJECT/'native'/f'at1_{name}.cpp' for name in ('font_raster','name_text','story_controls')),
                     '-Wl,--gc-sections','-o',exe])

            def run_rejected(wire, reason):
                path = out/'rejected.at1ui'
                path.write_bytes(wire)
                result = subprocess.run(list(map(str, [exe, elf_path, path])),
                                        capture_output=True, text=True, timeout=30)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(reason, result.stderr)

            for count in (previous_max, previous_max+1):
                payload, report = comp.compile_package(elf, {**catalog, 'records': records[:count]})
                self.assertEqual(report['count'], count)
                unchanged, _ = comp.edit_package(elf, payload, {
                    'base_sha256': hashlib.sha256(payload).hexdigest(), 'targets': {}})
                self.assertEqual(payload, unchanged)
                path = out/'static.at1ui'
                path.write_bytes(payload)
                self.assertIn(f'UI_CAPACITY static={count} ', command([exe, elf_path, path]).stdout)
            for count, python_error, runtime_error in (
                (comp.MAX_STATIC_ROWS, 'truncated UI base row', 'truncated UI/ELF word'),
                (comp.MAX_STATIC_ROWS+1, 'UI base record count', 'UI target count'),
            ):
                header = payload[:40] + struct.pack('<I', count)
                with self.assertRaisesRegex(ValueError, python_error):
                    comp.edit_package(elf, header, {'base_sha256': hashlib.sha256(header).hexdigest(), 'targets': {}})
                run_rejected(header, runtime_error)
            with self.assertRaisesRegex(ValueError, 'UI record count'):
                comp.compile_package(elf, {**catalog, 'records': records[:1]*(comp.MAX_STATIC_ROWS+1)})
            # Valid authentic offsets and 255 translated glyphs per row can
            # still exceed the 4 MiB aligned guest pool. It is not the package
            # byte bound, nor any of the row count/size/source checks.
            long_rows = [{**row, 'ru': 'Ж'*(255-len(comp.PROTECTED.sub('',row['ru']))) + row['ru']}
                         for row in records]
            long_payload, report = comp.compile_package(elf, {**catalog, 'records': long_rows})
            self.assertEqual(report['count'], previous_max+1)
            self.assertLess(len(long_payload), comp.MAX_PACKAGE)
            run_rejected(long_payload, 'shared immutable text pool capacity exceeded')


class DialogueFontAdmissionTests(unittest.TestCase):
    def test_missing_glyph_preserves_original_dialogue(self):
        cxx = os.environ.get('CXX') or shutil.which('clang++')
        if not cxx:
            self.skipTest('requires Clang C++20 for the native runtime headers')
        with tempfile.TemporaryDirectory(prefix='at1-dialogue-font-', dir=os.environ.get('AGENT_OUT_DIR')) as folder:
            exe = Path(folder)/'dialogue-font'
            command([cxx, '-std=c++20', '-O1', '-w', '-ffunction-sections', '-fdata-sections',
                     '-DUI_TEST_DIALOGUE_ADMISSION',
                      '-I', PROJECT/'native', '-I', PROJECT/'upstream/runtime/runtime/include',
                     PROJECT/'tests/native_ui_text_test.cpp', *ui_text_sources(PROJECT), '-Wl,--gc-sections', '-o', exe])
            result = command([exe])
            self.assertIn('DIALOGUE_FONT complete_line=PASS', result.stdout)
            self.assertIn('guest_unchanged=PASS next_line=PASS', result.stdout)


class UITests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not all(path is not None and path.is_file() for path in (ELF, CATALOG)):
            raise unittest.SkipTest('retail AT1_ELF and AT1_UI_SOURCE_CATALOG or AT1_PRIVATE_ROOT required')
        cls.out = Path(os.environ['AGENT_OUT_DIR'])/'native-ui-text'
        cls.out.mkdir(exist_ok=True)
        (cls.out/'cpu-result.txt').write_text('NOT EXECUTED: see test runner failure\n')
        (cls.out/'source-receipt.json').write_text('{}\n')
        cls.elf = ELF.read_bytes()
        cls.catalog = comp.load_json(CATALOG)
        cls.workbook_payload, cls.workbook_report = comp.compile_package(cls.elf,cls.catalog)
        cls.package = CANONICAL_UI
        cls.payload = cls.package.read_bytes()

    def test_workbook_plus_viola_and_system_spacing_reproduces_canonical_package(self):
        output = self.out/'basic-ui.at1ui'
        receipt = self.out/'compile-receipt.json'
        args = [sys.executable, PROJECT/'tools/compile_native_ui_text.py', '--elf', ELF]
        command([*args, '--catalog', CATALOG, '--add-viola-caption', '--output', output, '--report', receipt])
        report = json.loads(receipt.read_text())
        self.assertEqual((report['count'], report['direct_candidates'], report['deferred_templates']), (264, 263, 1))
        self.assertEqual(report['base_sha256'], WORKBOOK_UI_SHA256)
        base = output.read_bytes()
        edits = json.loads(SYSTEM_UI_EDITS.read_text())
        self.assertEqual(report['package_sha256'], edits['base_sha256'])
        self.assertEqual([row['id'] for row in report['added_records']], ['SLPS_256.04:ui/cstr/008b3230'])
        self.assertEqual(hashlib.sha256(self.payload).hexdigest(), CANONICAL_UI_SHA256)
        ja = 'レーヴァテイル'.encode('cp932') + b'\0'
        ru = 'Рейватель'.encode('cp932') + b'\0'
        row = struct.pack('<4I', 0x8b3230, len(ja), len(ru), 0) + ja + ru
        self.assertEqual(base, self.workbook_payload[:40] + struct.pack('<I', 264)
                         + self.workbook_payload[44:] + row)
        final = self.out/'ui-with-system-spacing.at1ui'
        final_report = self.out/'spacing-report.json'
        command([*args, '--base-package', output, '--edits', SYSTEM_UI_EDITS, '--output', final, '--report', final_report])
        self.assertEqual(json.loads(final_report.read_text())['changed_ids'], ['SLPS_256.04:ui/cstr/00937970'])
        self.assertEqual(final.read_bytes(), self.payload)

        # The verified append can still consume the exact compiled workbook;
        # applying it again to the current package must refuse without output.
        workbook = self.out/'workbook-base.at1ui'
        workbook.write_bytes(self.workbook_payload)
        via_base = self.out/'ui-from-workbook-base.at1ui'
        command([*args, '--base-package', workbook, '--add-viola-caption', '--output', via_base])
        self.assertEqual(via_base.read_bytes(), base)
        refused = self.out/'duplicate-viola.at1ui'
        result = subprocess.run(list(map(str, [*args, '--base-package', self.package, '--add-viola-caption',
                                                '--output', refused])), capture_output=True, text=True, timeout=30)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('exact approved 263-row workbook base', result.stderr)
        self.assertFalse(refused.exists())
        with self.assertRaisesRegex(ValueError, 'ELF/catalog binding drift'):
            comp.add_viola_caption(self.elf[:-1]+bytes([self.elf[-1]^1]), self.workbook_payload)

    def test_source_package_and_refusals(self):
        self.assertEqual(self.workbook_report['count'],263)
        self.assertEqual(self.workbook_report['direct_candidates'],262)
        self.assertEqual(self.workbook_report['deferred_templates'],1)
        self.assertEqual(hashlib.sha256(self.workbook_payload).hexdigest(), WORKBOOK_UI_SHA256)
        for r in self.catalog['records']:
            self.assertEqual(comp.tokens(r['ja']),comp.tokens(r['ru']))
        for mutate in (
            lambda c: c['records'][0].update(offset_hex='0x0084e299'),
            lambda c: c['records'][0].update(source_hex='ff00'),
            lambda c: c['records'][0].update(ru='bad\0text'),
            lambda c: c['records'][0].update(ru='\ue000'),
            lambda c: c['records'].append(c['records'][0]),
            lambda c: c['records'][-1].update(id='fake'),
        ):
            bad=copy.deepcopy(self.catalog);mutate(bad)
            with self.assertRaises(ValueError):comp.compile_package(self.elf,bad)
        with self.assertRaises(ValueError):comp.compile_package(self.elf[:-1]+b'X',self.catalog)
        bad=copy.deepcopy(self.catalog)
        row=next(r for r in bad['records'] if 'IM04' in r['ja']);row['ru']=row['ru'].replace('IM04','IM03')
        with self.assertRaisesRegex(ValueError,'protected'):comp.compile_package(self.elf,bad)
        # Mapping is PT_LOAD-based: identical physical offsets need not imply the
        # retail VA displacement for another segment layout.
        self.assertEqual(comp.guest_address([(0x100,0x700000,0x100,0x200)],0x120,10),0x700020)
        with self.assertRaises(ValueError):comp.guest_address([(0x100,0x700000,10,100)],0x108,8)

    def test_authored_capacity_and_independent_external_slots(self):
        candidates = private_path('localization/ru-campaign/candidates', 'AT1_UI_CAPACITY_CANDIDATES')
        batches = sorted(candidates.glob('ui-*.json')) if candidates else []
        if not batches:
            self.skipTest('requires the private authored UI campaign candidate batches')
        legacy_max, new_max = 4096, comp.MAX_STATIC_ROWS
        records = []
        for file in batches:
            batch = comp.load_json(file)
            self.assertEqual(batch['format'], self.catalog['format'], file.name)
            self.assertEqual(batch['source']['sha256'], self.catalog['source']['sha256'], file.name)
            records.extend(batch['records'])
            # Not a corpus audit: retain just one witness from a level of
            # growth that used to be rejected by the wire count alone.
            if any(not comp.tokens(row['ru']) and any(ch in comp.RUSSIAN for ch in row['ru'])
                   for row in records[legacy_max:]):
                break
        self.assertGreater(len(records), legacy_max, 'not enough real authored UI records')
        last = next(row for row in records[legacy_max:]
                    if not comp.tokens(row['ru']) and any(ch in comp.RUSSIAN for ch in row['ru']))
        # Use deliberately non-monotone physical offsets; sorting the actual
        # Target vector would break the wire row and the existing lease IDs.
        rows = sorted(records[:legacy_max], key=lambda r: int(r['offset_hex'],16), reverse=True) + [last]
        catalog = {**self.catalog, 'records': rows}
        self.assertEqual(len({r['id'] for r in rows}), legacy_max+1)
        payload, report = comp.compile_package(self.elf, catalog)
        self.assertEqual(report['count'], legacy_max+1)
        self.assertEqual(struct.unpack_from('<I', payload, 40)[0], legacy_max+1)
        pairs = comp.font_pairs(self.elf)
        pos = 44
        for row in rows:
            off, ns, nt, flags = comp.ROW.unpack_from(payload, pos)
            self.assertEqual(off, int(row['offset_hex'],16))
            pos += comp.ROW.size
            self.assertEqual(payload[pos:pos+ns], bytes.fromhex(row['source_hex']))
            self.assertEqual(payload[pos:pos+ns], self.elf[off:off+ns])
            self.assertEqual(payload[pos+ns:pos+ns+nt], comp.lower(row['ru'], pairs))
            self.assertEqual(flags, comp.tokens(row['ja']).count('%s'))
            pos += ns+nt
        self.assertEqual(pos, len(payload))
        self.assertEqual(comp.edit_package(self.elf, payload, {'base_sha256': report['package_sha256'], 'targets': {}})[0], payload)
        with self.assertRaisesRegex(ValueError, 'UI record count'):
            comp.compile_package(self.elf, {**catalog, 'records': rows[:1]*(new_max+1)})

        exe = self.out/'ui-capacity'
        command(['clang++','-std=c++20','-O1','-w','-ffunction-sections','-fdata-sections',
                 '-DUI_TEST_CAPACITY','-I',PROJECT/'native',
                 '-I',PROJECT/'upstream/runtime/runtime/include',PROJECT/'tests/native_ui_text_test.cpp', *ui_text_sources(PROJECT),
                 *(PROJECT/'native'/f'at1_{name}.cpp' for name in ('font_raster','name_text','story_controls')),
                 '-Wl,--gc-sections','-o',exe])
        package = self.out/'authored-capacity.at1ui'
        package.write_bytes(payload)
        result = command([exe,ELF,package])
        self.assertIn('UI_CAPACITY static=4097', result.stdout)
        print(result.stdout.strip(), f"package_sha256={report['package_sha256']}", flush=True)
        for count, reader_refusal, native_refusal in (
            (new_max, 'truncated UI base row', 'truncated UI/ELF word'),
            (new_max+1, 'UI base record count', 'UI target count'),
        ):
            # Historic retail has fewer authored rows than the new maximum;
            # the envelope must admit the bound itself and refuse count+1.
            bad = payload[:40] + struct.pack('<I', count)
            with self.assertRaisesRegex(ValueError, reader_refusal):
                comp.edit_package(self.elf,bad,{'base_sha256':hashlib.sha256(bad).hexdigest(),'targets':{}})
            boundary = self.out/f'capacity-count-{count}.at1ui'
            boundary.write_bytes(bad)
            refused = subprocess.run(list(map(str,[exe,ELF,boundary])),capture_output=True,text=True,timeout=30)
            self.assertNotEqual(refused.returncode,0)
            self.assertIn(native_refusal,refused.stderr)

    def test_packaged_nemo_labels_edit_without_private_catalog(self):
        base = self.package
        elf = ELF
        original = self.payload
        self.assertEqual(hashlib.sha256(original).hexdigest(), CANONICAL_UI_SHA256)
        edits = self.out/'nemo-label-edits.json'
        output = self.out/'edited-ui.at1ui'
        ids = {'SLPS_256.04:ui/cstr/0091cdb8', 'SLPS_256.04:ui/cstr/0093a5f0'}
        expected = copy.deepcopy(self.catalog)
        for row in expected['records']:
            if row['id'] == 'SLPS_256.04:ui/cstr/00937970':
                row['ru'] = json.loads(SYSTEM_UI_EDITS.read_text())['targets'][row['id']]
        rows = [row for row in expected['records'] if row['id'] in ids]
        self.assertEqual({(r['id'], r['ja'], r['ru']) for r in rows},
                         {(id_, '空港都市ネモ', 'Немо — город-аэропорт') for id_ in ids})
        for row in rows:
            row['ru'] = 'Город-аэропорт Немо'
        self.assertEqual(len(rows), 2)
        data = {'base_sha256': hashlib.sha256(original).hexdigest(),
                'targets': {id_: 'Город-аэропорт Немо' for id_ in sorted(ids)}}
        args = [sys.executable, PROJECT/'tools/compile_native_ui_text.py', '--elf', elf,
                '--base-package', base, '--edits', edits, '--output', output]
        def run():
            edits.write_text(json.dumps(data, ensure_ascii=False), encoding='utf-8')
            return command(args)

        run()
        edited_workbook, _ = comp.compile_package(self.elf, expected)
        appended = comp.add_viola_caption(self.elf, self.workbook_payload)[0][len(self.workbook_payload):]
        self.assertEqual(output.read_bytes(), edited_workbook[:40] + original[40:44]
                         + edited_workbook[44:] + appended)
        exe = self.out/'nemo-ui-probe'
        compile_nemo_probe(exe)
        pairs = comp.font_pairs(self.elf)
        target = comp.lower('Город-аэропорт Немо', pairs).hex()
        self.assertIn('PASS Nemo native entry', command([exe, elf, output, target]).stdout)
        output.unlink()
        data['targets'] = {}
        run()
        self.assertEqual(output.read_bytes(), original)
        output.unlink()
        for change, why in (
            ({'base_sha256': WORKBOOK_UI_SHA256}, 'base package SHA-256'),
            ({'targets': {'SLPS_256.04:ui/cstr/0091cdb9': 'Немо'}}, 'unknown UI label ID'),
            ({'targets': {min(ids): 'Немо%s'}}, 'protected native controls'),
            ({'targets': {min(ids): 'Немо\x00'}}, 'unsupported authored scalar'),
            ({'targets': {min(ids): 'Н'*256}}, 'native glyph counter exceeds 255'),
        ):
            edits.write_text(json.dumps(data | change, ensure_ascii=False), encoding='utf-8')
            refused = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=30)
            self.assertNotEqual(refused.returncode, 0)
            self.assertIn(why, refused.stderr)
            self.assertFalse(output.exists())
        self.assertEqual(base.read_bytes(), original)

    def test_ellipsis_compiler_and_choice_producer(self):
        pairs = comp.font_pairs(self.elf)
        for text in ('…Да', 'Д…а', 'Да…'):
            with self.subTest(text=text):
                raw = comp.lower(text, pairs)
                self.assertEqual(raw.count(b'\xf0\xa0'), 1)
                self.assertEqual(len(raw), 2*len(text)+1)
                self.assertNotIn(b'\x81\x63', raw)
        text = '…IM04CR%s…'
        raw = comp.lower(text, pairs)
        self.assertEqual(raw, b'\xf0\xa0IM04CR%s\xf0\xa0\0')
        self.assertEqual(comp.tokens(text), ['IM04', 'CR', '%s'])
        for text in ('\ue000', '\ue05f', '\ue060', '\ue100', 'é', '🙂'):
            with self.subTest(text=repr(text)), self.assertRaises((ValueError, UnicodeError)):
                comp.lower(text, pairs)
        # The real V3 choice producer, not a separate test-only encoder. Source,
        # approved catalogs/overlays and original EVD bytes remain immutable.
        source, catalog, overlay = self.ellipsis_choice_fixture()
        before = copy.deepcopy(overlay)
        payload = story.compile_package(source, catalog, overlay)
        rows = list(story_rows(payload))
        self.assertEqual(len(rows), 3)
        self.assertTrue(all(is_choice for _, _, _, is_choice in rows))
        for _, _, raw, _ in rows:
            self.assertEqual(raw.count(b'\xf0\xa0'), 1)
            self.assertNotIn(b'\x81\x63', raw)
        self.assertEqual(overlay, before)
        for text in ('\ue05f', '\ue060', 'é'):
            bad = copy.deepcopy(overlay)
            next(iter(bad['targets'].values()))['segments'][0]['text'] = text
            with self.subTest(choice=repr(text)), self.assertRaises((ValueError, UnicodeError)):
                story.compile_package(source, catalog, bad)

    def ellipsis_choice_fixture(self):
        if not hasattr(self.__class__, 'choice_fixture'):
            retail = private_path('retail-files', 'AT1_RETAIL_FILES')
            catalog_path = private_path('localization/retail-catalog.json', 'AT1_RETAIL_CATALOG')
            if (retail is None or catalog_path is None or not catalog_path.is_file()
                    or not (retail/'SLPS_256.04').is_file() or not (retail/'RPK.BIN').is_file()):
                self.skipTest('retail source files and catalog required for the original choice producer')
            source = story.resources.Source(retail)
            catalog = story.load_json(catalog_path)
            ids = ('Event/377.evd:choice/0/0', 'Event/377.evd:choice/0/1', 'Event/377.evd:choice/1/0')
            rows = {r['id']: r for r in catalog['records']}
            overlay = {'format': story.resources.OVERLAY_FORMAT, 'binding': story.BINDING,
                       'targets': {key: {'source_sha256': rows[key]['source_sha256'],
                                         'segments': [{'kind': 'text', 'text': text}]}
                                   for key, text in zip(ids, ('…Да', 'Д…а', 'Да…'))}}
            self.__class__.choice_fixture = source, catalog, overlay
        return self.choice_fixture

    def test_native_ellipsis_ui_and_evd_choices(self):
        if GENERATED is None or not GENERATED.is_dir():
            self.skipTest('text-stage AT1_WIDE_GENERATED or AT1_PRIVATE_ROOT required')
        out = self.out/'ellipsis'
        out.mkdir()
        # Only disposable fixture copies receive authored punctuation. The
        # approved UI catalog and opening translation remain byte-for-byte intact.
        catalog = copy.deepcopy(self.catalog)
        for row, text in zip(catalog['records'], ('…Да', 'Д…а', 'Да…')):
            row['ru'] = text
        templ = next(r for r in catalog['records'] if '%s' in r['ja'])
        templ['ru'] = '…'+templ['ru']+'…'
        controlled = next(r for r in catalog['records'] if 'IM' in r['ja'] and 'CR' in r['ja'])
        controlled['ru'] = '…'+''.join(comp.tokens(controlled['ja']))+'Да…'
        # The focused native probe consumes exactly these five source-bound rows.
        catalog['records'] = catalog['records'][:3]+[templ, controlled]
        ui_payload, _ = comp.compile_package(self.elf, catalog)
        ui_package = out/'ellipsis.at1ui'
        ui_package.write_bytes(ui_payload)
        source, source_catalog, overlay = self.ellipsis_choice_fixture()
        literal_ids = {*(f'Event/517.evd:choice/1/{i}' for i in range(4)), 'Event/660.evd:choice/2/0'}
        literal_targets = {r['id']: {'source_sha256': r['source_sha256'], 'segments': [
            {'kind': 'text', 'text': 'Номер №'} if s['kind'] == 'text' else s for s in r['segments']]}
            for r in source_catalog['records'] if r['id'] in literal_ids}
        payload = story.compile_package(source, source_catalog,
                                        overlay | {'targets': overlay['targets'] | literal_targets})
        package = out/'choices.at1ru'
        package.write_bytes(payload)
        staged = out/'staged'
        write_ui_text_fixture(staged,raw=GENERATED,elf=ELF)
        slices = out/'ui-slices.cpp'
        receipt = make_slices(staged, slices)
        exe = out/'native-ellipsis'
        command(['clang++', '-std=c++20', '-O1', '-w', '-ffunction-sections', '-fdata-sections',
                 '-I', PROJECT/'native', '-I', RUNTIME, '-I', staged,
                 PROJECT/'tests/native_ui_ellipsis_test.cpp', *ui_text_sources(PROJECT), PROJECT/'native/at1_name_text.cpp',
                 PROJECT/'native/at1_story_controls.cpp', PROJECT/'native/at1_input_prompts.cpp',
                 slices, '-Wl,--gc-sections', '-o', exe])
        result = command([exe, ELF, ui_package, package, source.rpk])
        self.assertIn('EVD_choices=8 protected_literal_choices=5', result.stdout)
        self.assertIn('original8163=PASS', result.stdout)
        (out/'native-result.txt').write_text(result.stdout+result.stderr)
        (out/'source-receipt.json').write_text(json.dumps(receipt, indent=2))
        # Native package admission must still refuse an unsupported private key,
        # even when the checksum and all retail source bindings remain valid.
        bad = bytearray(payload)
        at = 112
        for _ in range(struct.unpack_from('<I', bad, 108)[0]):
            at += 40 + struct.unpack_from('<I', bad, at+4)[0]
        bad[at+52:at+54] = b'\xf0\xa2'
        bad[-32:] = hashlib.sha256(bad[:-32]).digest()
        bad_package = out/'unknown-glyph.at1ru'
        bad_package.write_bytes(bad)
        refused = subprocess.run(list(map(str, [exe, ELF, ui_package, bad_package, source.rpk])),
                                 capture_output=True, text=True, timeout=180)
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn('Event/377.evd:choice/0/0: unsupported target glyph', refused.stderr)
        # F0A2 is UI-only metadata, not a glyph; the next private key is still unknown.
        bad_ui = bytearray(ui_payload)
        ns = struct.unpack_from('<I', bad_ui, 48)[0]
        bad_ui[60+ns:62+ns] = b'\xf0\xa3'
        bad_ui_package = out/'unknown-glyph.at1ui'
        bad_ui_package.write_bytes(bad_ui)
        refused_ui = subprocess.run(list(map(str, [exe, ELF, bad_ui_package, package, source.rpk])),
                                    capture_output=True, text=True, timeout=180)
        self.assertNotEqual(refused_ui.returncode, 0)
        self.assertIn('UI glyph absent from owned/original FontList', refused_ui.stderr)
        (out/'refusal-result.txt').write_text(refused.stdout+refused.stderr+refused_ui.stdout+refused_ui.stderr)
        print(result.stdout)

    def test_bundled_label_face_has_stock_and_translated_glyphs(self):
        from fontTools.ttLib import TTFont

        image = ins.PROFILE.validate(self.elf)
        system = ins.system_widget_binding(ins.PROFILE, image)
        labels = {image.u32(0x890b40 + i * 8) for i in range(14)}
        labels.update(image.u32(0x6f2028 + i * 4) for i in range(8))
        labels.update(source for row in system['choice_sources'] for source in row)
        self.assertEqual(len(labels), 26)
        text = [image.read(source, 17).split(b'\0', 1)[0].decode('cp932') for source in labels]
        reverse = {pair: ch for ch, pair in (comp.VIRTUAL_ASCII | comp.VIRTUAL_PUNCTUATION).items()}
        segments = comp.load_segments(self.elf)
        seen = set()
        pos = 44
        while pos < len(self.payload):
            off, size, translated_size, flags = comp.ROW.unpack_from(self.payload, pos)
            start = pos + comp.ROW.size + size
            pos = start + translated_size
            source = comp.guest_address(segments, off, size)
            if source not in labels:
                continue
            seen.add(source)
            target = self.payload[start:pos-1]
            self.assertTrue(not flags and 0 < len(target) <= 42 and len(target) % 2 == 0)
            pairs = [target[i:i+2] for i in range(0, len(target), 2)]
            text.append(''.join(reverse[pair] if pair in reverse else pair.decode('cp932') for pair in pairs))
        self.assertEqual(seen, labels)
        profiles = json.loads((PROJECT/'assets/fonts/profiles.json').read_text())
        profile = next(row for row in profiles['profiles'] if row['id'] == profiles['default_profile'])
        with TTFont(PROJECT/profile['file']) as font:
            cmap = font.getBestCmap()
            self.assertEqual({ch for ch in ''.join(text) + 'アЖ A' if not cmap.get(ord(ch))}, set())

class NativeUIConsumerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if ELF is None or GENERATED is None or not ELF.is_file() or not GENERATED.is_dir():
            raise unittest.SkipTest('authenticated raw AT1_GENERATED and retail AT1_ELF required')
        cls.temporary=tempfile.TemporaryDirectory(prefix='native-ui-consumers-',dir=os.environ.get('AGENT_OUT_DIR'))
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.out=Path(cls.temporary.name)
        cls.elf=ELF.read_bytes()
        cls.package=CANONICAL_UI
        cls.payload=cls.package.read_bytes()

    def test_instrumentation_and_actual_native_consumers(self):
        predecessor=compilation('battle_pointer',raw=GENERATED,elf=ELF)
        product=compilation('ui_text',raw=GENERATED,elf=ELF)
        staged=self.out/'staged'
        receipt=compile_until(staged,'ui_text',raw=GENERATED,elf=ELF)
        self.assertEqual(product.stages['text']['hooks']['0013F2E8']['event'], 'before')
        self.assertEqual(receipt['assets']['at1_ui_bindings.hpp'],
                         hashlib.sha256(product.files['at1_ui_bindings.hpp']).hexdigest())
        card_units = {f'unit_{unit}.cpp': predecessor.original[f'unit_{unit}.cpp'].decode()
                      for unit, *_ in ITEM_NAMES_AOT}
        mutations=[]
        for unit, lo, hi, old, new in (
            ('0070', '002C0624', '002C07C8', '+ 332u), c.r[2].w[0]);', '+ 328u), c.r[2].w[0]);'),
            ('006F', '002BF688', '002BF694', 'c.r[18].w[0] + 1584u', 'c.r[18].w[0] + 1600u'),
        ):
            with self.subTest(actor_card_aot=lo):
                name = f'unit_{unit}.cpp'
                original = card_units[name]
                begin, end = original.index(f'L_{lo}:'), original.index(f'L_{hi}:')
                changed = original[:begin] + original[begin:end].replace(old, new, 1) + original[end:]
                self.assertNotEqual(original, changed)
                mutations.append((name,changed.encode()))
        assert_raw_mutations_rejected(self.out,mutations,raw=GENERATED,elf=ELF)
        # These consumers now share decoded events; there is no mutable
        # predecessor with a separately ordered UI patch pass.
        copy = product.stages['text']['hooks']['0013F2E8']
        self.assertEqual(copy['callee'], 'ps2::at1_text::publish_dialogue')
        self.assertEqual(copy['result'], 'return_true')
        with self.assertRaisesRegex(ValueError,'existing output'):product.write(staged)
        command(['clang++','-std=c++20','-fsyntax-only','-w','-I',PROJECT/'native','-I',RUNTIME,staged/'unit_000C.cpp'])
        consumer=self.out/'ui-consumer'
        write_ui_text_fixture(consumer,raw=GENERATED,elf=ELF)
        slices=self.out/'ui-slices.cpp'
        source_receipt=make_slices(consumer,slices)
        exe=self.out/'ui-cpu'
        command(['clang++','-std=c++20','-O1','-w','-ffunction-sections','-fdata-sections',
                 '-I',PROJECT/'native','-I',RUNTIME,'-I',consumer,
                 PROJECT/'tests/native_ui_text_test.cpp', *ui_text_sources(PROJECT),PROJECT/'native/at1_font_raster.cpp',PROJECT/'native/at1_name_text.cpp',PROJECT/'native/at1_story_controls.cpp',PROJECT/'native/at1_input_prompts.cpp',slices,'-Wl,--gc-sections','-o',exe])
        result=command([exe,ELF,self.package])
        (self.out/'cpu-result.txt').write_text(result.stdout+result.stderr)
        (self.out/'source-receipt.json').write_text(json.dumps(source_receipt,indent=2))
        print(result.stdout)
        bad_cases=[]
        bad=bytearray(self.payload);struct.pack_into('<I',bad,40,comp.MAX_STATIC_ROWS+1);bad_cases.append((bad,'UI target count'))
        bad=bytearray(self.payload);struct.pack_into('<I',bad,56,2);bad_cases.append((bad,'UI unbound printf template slots'))
        bad=bytearray(self.payload);bad[60]^=1;bad_cases.append((bad,'UI actual ELF C-string drift'))
        ns=struct.unpack_from('<I',self.payload,48)[0]
        bad=bytearray(self.payload);bad[60+ns:62+ns]=bytes.fromhex('f0a3');bad_cases.append((bad,'UI glyph absent'))
        bad=bytearray(self.payload);bad[60+ns:62+ns]=bytes.fromhex('f0a2');bad_cases.append((bad,'UI nonbreaking space must join two plain text tokens'))
        bad_cases.append((self.payload[:-1],'truncated UI package'))
        bad_cases.append((self.payload+b'X','UI package EOF'))
        for i,(payload,reason) in enumerate(bad_cases):
            path=self.out/f'negative-{i}.at1ui';path.write_bytes(payload)
            refused=subprocess.run([str(exe),str(ELF),str(path)],capture_output=True,text=True,timeout=30)
            self.assertNotEqual(refused.returncode,0)
            self.assertIn(reason,refused.stderr)
        (self.out/'native-refusals.json').write_text(json.dumps({'cases':[reason for _,reason in bad_cases],'pass':True},indent=2))

if __name__=='__main__':unittest.main()
