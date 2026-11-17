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
import struct
import subprocess
import sys
import unittest

PROJECT = Path(__file__).resolve().parents[1]
WS = Path('/home/xipong/agent-work-main')
PRIVATE = WS/'builds/ArTonelicoNative/private'
sys.path.insert(0, str(PROJECT/'tools'))
import compile_native_ui_text as comp
import instrument_ui_text_units as ins
import compile_native_text_overlay as story


def choice_targets(payload):
    rows = []
    cursor = 108
    while cursor < len(payload)-32:
        event, ordinal, offset, ns, nt, ne = struct.unpack_from('<6I', payload, cursor)
        rows.append((event, ordinal, payload[cursor+88+ne:cursor+88+ne+nt]))
        cursor += 88+ne+nt
    if cursor != len(payload)-32:
        raise AssertionError('choice package EOF')
    return rows

ELF = PRIVATE/'retail-files/SLPS_256.04'
CATALOG = PRIVATE/'localization/ru-opening/delivery/basic-ui-ru.source-bound.json'
GENERATED = PRIVATE/'generated/retail-2f0a3fe2-text-ascii'
RUNTIME = PRIVATE/'runtime-desktop-v2/runtime/include'


def command(args, **kwargs):
    p = subprocess.run(list(map(str,args)), capture_output=True, text=True, timeout=180, **kwargs)
    if p.returncode:
        raise AssertionError(f'{args}\n{p.returncode}\n{p.stdout}\n{p.stderr}')
    return p


def make_slices(folder, output):
    # Every included instruction is from the actual staged AOT. Omitted callees
    # throw; there are no native-consumer success stubs.
    spans = {
        '000C': [(0x130adc,0x131a8c),(0x131a8c,0x132e54),(0x132fec,0x133ad0)],
        '0003': [(0x10e5ec,0x10e79c),(0x10ecbc,0x10ed04)],
        '0005': [(0x116510,0x116588)],
        '0007': [(0x11e0ec,0x11e2dc),(0x11e830,0x11efbc)],
        '0004': [(0x1138f4,0x113900)],
        '000F': [(0x13f2ac,0x13f2f4)],
        '0021': [(0x185120,0x185170)],
        '006F': [(0x2bf1b4,0x2bf218)],
        '00B5': [(0x3d6f50,0x3d71a0),(0x3d7350,0x3d7508)],
    }
    parts = ['#include "at1_ui_text.hpp"\n#include "at1_input_prompts.hpp"\n#include "units.hpp"\n#include <stdexcept>\nnamespace gen { using namespace ps2;\n']
    refs = set()
    receipt = {}
    for unit, ranges in spans.items():
        src = (folder/f'unit_{unit}.cpp').read_text()
        body = ''
        for lo, hi in ranges:
            raw = src[src.index(f'L_{lo:08X}:'):src.index(f'L_{hi:08X}:')]
            receipt[f'{unit}:{lo:08x}-{hi:08x}'] = hashlib.sha256(raw.encode()).hexdigest()
            # Equivalent to the parent's required observe-first composition;
            # do NOT edit the existing core from this worker lane.
            if 'at1_ui_text::observe(' not in (PROJECT/'native/at1_text_overlay.cpp').read_text():
                for pc in (0x1321d4,0x132cd8):
                    old = f'if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;'
                    raw = raw.replace(old, f'if (ps2::at1_ui_text::observe(c, 0x{pc:08X}u)) return;\n    '+old)
            body += raw
        if unit == '006F':
            body += 'L_002BF218: throw std::runtime_error("EXPECTED menu producer boundary 2bf218");\n'
        if unit == '000F':
            body += 'L_0013F2F4: throw std::runtime_error("EXPECTED copied UI measure boundary 13f2f4");\n'
        labels = set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
        cases = [(n,l) for n,l in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',src) if l in labels]
        table = re.search(r'const std::uint16_t entries_'+unit+r'\[4096\] = \{.*?\n\};',src,re.S)[0]
        parts += [table, f'\nvoid unit_{unit}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\ndispatch_entry:\nswitch(entry){{\n',
                  ''.join(f'case {n}u: goto {l};\n' for n,l in cases),
                  'default: throw std::runtime_error("unexecuted native UI slice edge");}\n',body,'}\n']
        refs.update(re.findall(r'\bunit_([0-9A-F]{4})\(c,',body))
    for unit in refs-spans.keys():
        parts += [f'void unit_{unit}(Cpu&,std::uint32_t,std::uint32_t){{throw std::runtime_error("unexecuted native UI callee {unit}");}}\n']
    parts += ['}\nnamespace ps2 { void dispatch(Cpu &c,std::uint32_t,std::uint32_t depth){switch(c.pc&~0x3fffu){\n']
    for unit in spans:
        source = (folder/f'unit_{unit}.cpp').read_text()
        base = int(re.search(r'^L_([0-9A-F]+):',source,re.M)[1],16)&~0x3fff
        parts += [f'case 0x{base:x}: gen::unit_{unit}(c,gen::entries_{unit}[(c.pc-0x{base:x})>>2],depth);return;\n']
    parts += ['default: throw std::runtime_error("unexecuted native UI dispatch");}}}\n']
    output.write_text(''.join(parts))
    return receipt


class UITests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = Path(os.environ['AGENT_OUT_DIR'])/'native-ui-text'
        cls.out.mkdir(exist_ok=True)
        (cls.out/'cpu-result.txt').write_text('NOT EXECUTED: see test runner failure\n')
        (cls.out/'source-receipt.json').write_text('{}\n')
        cls.elf = ELF.read_bytes()
        cls.catalog = comp.load_json(CATALOG)
        cls.payload, cls.report = comp.compile_package(cls.elf,cls.catalog)
        cls.package = cls.out/'basic-ui.at1ui'
        cls.package.write_bytes(cls.payload)
        (cls.out/'compile-receipt.json').write_text(json.dumps(cls.report,ensure_ascii=False,indent=2))

    def test_source_package_and_refusals(self):
        self.assertEqual(self.report['count'],263)
        self.assertEqual(self.report['direct_candidates'],262)
        self.assertEqual(self.report['deferred_templates'],1)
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
        payload = story.compile_package(source, catalog, overlay, 3)
        rows = choice_targets(payload)
        self.assertEqual(len(rows), 3)
        self.assertTrue(all(ordinal & 0x80000000 for _, ordinal, _ in rows))
        for _, _, raw in rows:
            self.assertEqual(raw.count(b'\xf0\xa0'), 1)
            self.assertNotIn(b'\x81\x63', raw)
        old = story.compile_package(source, catalog, overlay, 3, virtual_ascii=False)
        self.assertTrue(all(raw.count(b'\x81\x63') == 1 and b'\xf0\xa0' not in raw
                            for _, _, raw in choice_targets(old)))
        self.assertEqual(overlay, before)
        for text in ('\ue05f', '\ue060', 'é'):
            bad = copy.deepcopy(overlay)
            next(iter(bad['targets'].values()))['segments'][0]['text'] = text
            with self.subTest(choice=repr(text)), self.assertRaises((ValueError, UnicodeError)):
                story.compile_package(source, catalog, bad, 3)

    def ellipsis_choice_fixture(self):
        if not hasattr(self.__class__, 'choice_fixture'):
            source = story.resources.Source(PRIVATE/'retail-files')
            catalog = story.load_json(PRIVATE/'localization/retail-catalog.json')
            ids = ('Event/377.evd:choice/0/0', 'Event/377.evd:choice/0/1', 'Event/377.evd:choice/1/0')
            rows = {r['id']: r for r in catalog['records']}
            overlay = {'format': story.resources.OVERLAY_FORMAT, 'binding': story.BINDING,
                       'targets': {key: {'source_sha256': rows[key]['source_sha256'],
                                         'segments': [{'kind': 'text', 'text': text}]}
                                   for key, text in zip(ids, ('…Да', 'Д…а', 'Да…'))}}
            self.__class__.choice_fixture = source, catalog, overlay
        return self.choice_fixture

    def test_native_ellipsis_ui_and_evd_choices(self):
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
        payload = story.compile_package(source, source_catalog, overlay, 3)
        package = out/'choices.at1ru'
        package.write_bytes(payload)
        staged = out/'staged'
        ins.instrument(GENERATED, staged, ELF, ins.snapshot(GENERATED, ELF))
        slices = out/'ui-slices.cpp'
        receipt = make_slices(staged, slices)
        exe = out/'native-ellipsis'
        command(['clang++', '-std=c++20', '-O1', '-w', '-ffunction-sections', '-fdata-sections',
                 '-DUI_TEST_CORE_HAS_SHARED_HEAP', '-I', PROJECT/'native', '-I', RUNTIME, '-I', staged,
                 PROJECT/'tests/native_ui_ellipsis_test.cpp', PROJECT/'native/at1_name_text.cpp',
                 PROJECT/'native/at1_story_controls.cpp', PROJECT/'native/at1_input_prompts.cpp',
                 slices, '-Wl,--gc-sections', '-o', exe])
        result = command([exe, ELF, ui_package, package, source.rpk])
        self.assertIn('EVD_choices=3', result.stdout)
        self.assertIn('original8163=PASS', result.stdout)
        (out/'native-result.txt').write_text(result.stdout+result.stderr)
        (out/'source-receipt.json').write_text(json.dumps(receipt, indent=2))
        # Native package admission must still refuse an unsupported private key,
        # even when the checksum and all retail source bindings remain valid.
        bad = bytearray(payload)
        ne = struct.unpack_from('<I', bad, 108+20)[0]
        bad[108+88+ne:108+88+ne+2] = b'\xf0\xa1'
        bad[-32:] = hashlib.sha256(bad[:-32]).digest()
        bad_package = out/'unknown-glyph.at1ru'
        bad_package.write_bytes(bad)
        refused = subprocess.run(list(map(str, [exe, ELF, ui_package, bad_package, source.rpk])),
                                 capture_output=True, text=True, timeout=180)
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn('Event/377.evd:choice/0/0: unsupported target glyph', refused.stderr)
        # The UI loader has the same closed extension; F0A1 is NOT punctuation.
        bad_ui = bytearray(ui_payload)
        ns = struct.unpack_from('<I', bad_ui, 48)[0]
        bad_ui[60+ns:62+ns] = b'\xf0\xa1'
        bad_ui_package = out/'unknown-glyph.at1ui'
        bad_ui_package.write_bytes(bad_ui)
        refused_ui = subprocess.run(list(map(str, [exe, ELF, bad_ui_package, package, source.rpk])),
                                    capture_output=True, text=True, timeout=180)
        self.assertNotEqual(refused_ui.returncode, 0)
        self.assertIn('UI glyph absent from owned/original FontList', refused_ui.stderr)
        (out/'refusal-result.txt').write_text(refused.stdout+refused.stderr+refused_ui.stdout+refused_ui.stderr)
        print(result.stdout)

    def test_instrumentation_and_actual_native_consumers(self):
        binding=ins.snapshot(GENERATED,ELF)
        staged=self.out/'staged'
        receipt=ins.instrument(GENERATED,staged,ELF,binding)
        self.assertEqual(set(receipt['hooks']),{f'{pc:08X}' for pc in ins.HOOKS})
        self.assertEqual(set(receipt['hooks'].values()),{'unit_000C.cpp'})
        self.assertEqual(receipt['delegated_copies'],['0013F2E8'])
        # Missing/reordered source-copy observer cannot silently produce an AOT
        # stage that only passes synthetic direct-C-string tests.
        marker='    if (ps2::at1_text::observe(c, 0x0013F2E8u)) return;\n'
        store='    st32((c.r[17].w[0] + 64u), c.r[16].w[0]);\n'
        for case in ('missing','after-store'):
            bad_input=self.out/f'bad-copy-{case}';bad_input.mkdir()
            for name in ('units.hpp','unit_000C.cpp'):
                (bad_input/name).write_bytes((GENERATED/name).read_bytes())
            src=(GENERATED/'unit_000F.cpp').read_text()
            changed=src.replace(marker,'',1) if case=='missing' else src.replace(marker+store,store+marker,1)
            self.assertNotEqual(src,changed)
            (bad_input/'unit_000F.cpp').write_text(changed)
            with self.assertRaisesRegex(ValueError,'source-copy observer'):
                ins.instrument(bad_input,self.out/f'bad-copy-out-{case}',ELF,ins.snapshot(bad_input,ELF))
        # Check all preserved bytes after exact inverse of ONLY our stage. v9's
        # pointer/widescreen/etc stage must be composed after UI, not overwritten.
        original=(GENERATED/'unit_000C.cpp').read_bytes()
        transformed=(staged/'unit_000C.cpp').read_text()
        inverse=ins.inverse_text_layout(transformed).replace('#include "at1_ui_text.hpp"\n','',1)
        for pc in ins.HOOKS:
            inverse=inverse.replace(f'    if (ps2::at1_ui_text::observe(c, 0x{pc:08X}u)) return;\n','',1)
        inverse=re.sub(r'^    if \(ps2::at1_input_prompts::observe[^\n]*\n', '', inverse, flags=re.M).replace('#include "at1_input_prompts.hpp"\n','',1)
        self.assertEqual(inverse.encode(),original)
        v9=PRIVATE/'generated/retail-2f0a3fe2-desktop-v9'
        staged9=self.out/'staged-v9'
        receipt9=ins.instrument(v9,staged9,ELF,ins.snapshot(v9,ELF))
        current=ins.inverse_text_layout((staged9/'unit_000C.cpp').read_text()).replace('#include "at1_ui_text.hpp"\n','',1)
        for pc in ins.HOOKS:
            current=current.replace(f'    if (ps2::at1_ui_text::observe(c, 0x{pc:08X}u)) return;\n','',1)
        current=re.sub(r'^    if \(ps2::at1_input_prompts::observe[^\n]*\n', '', current, flags=re.M).replace('#include "at1_input_prompts.hpp"\n','',1)
        self.assertEqual(current.encode(),(v9/'unit_000C.cpp').read_bytes())
        command(['clang++','-std=c++20','-fsyntax-only','-w','-I',PROJECT/'native','-I',RUNTIME,staged9/'unit_000C.cpp'])
        (self.out/'v9-compatibility.json').write_text(json.dumps({'hooks':receipt9['hooks'],'delegated_copies':receipt9['delegated_copies'],'inverse_equals_v9':True,'syntax':True},indent=2))
        with self.assertRaises(ValueError):ins.instrument(GENERATED,staged,ELF,binding)
        with self.assertRaisesRegex(ValueError,'already'):ins.instrument(staged,self.out/'twice',ELF,ins.snapshot(staged,ELF))
        command(['clang++','-std=c++20','-fsyntax-only','-w','-I',PROJECT/'native','-I',RUNTIME,staged/'unit_000C.cpp'])
        slices=self.out/'ui-slices.cpp'
        source_receipt=make_slices(staged,slices)
        exe=self.out/'ui-cpu'
        heap_flags = ['-DUI_TEST_CORE_HAS_SHARED_HEAP'] if 'bool reserve_external_text_blob(' in (PROJECT/'native/at1_text_overlay.cpp').read_text() else []
        command(['clang++','-std=c++20','-O1','-w','-ffunction-sections','-fdata-sections',*heap_flags,
                 '-I',PROJECT/'native','-I',RUNTIME,'-I',staged,
                 PROJECT/'tests/native_ui_text_test.cpp',PROJECT/'native/at1_font_raster.cpp',PROJECT/'native/at1_name_text.cpp',PROJECT/'native/at1_story_controls.cpp',PROJECT/'native/at1_input_prompts.cpp',slices,'-Wl,--gc-sections','-o',exe])
        result=command([exe,ELF,self.package])
        (self.out/'cpu-result.txt').write_text(result.stdout+result.stderr)
        (self.out/'source-receipt.json').write_text(json.dumps(source_receipt,indent=2))
        print(result.stdout)
        bad_cases=[]
        bad=bytearray(self.payload);struct.pack_into('<I',bad,40,4097);bad_cases.append((bad,'UI target count'))
        bad=bytearray(self.payload);struct.pack_into('<I',bad,56,2);bad_cases.append((bad,'UI row identity/bounds'))
        bad=bytearray(self.payload);bad[60]^=1;bad_cases.append((bad,'UI actual ELF C-string drift'))
        ns=struct.unpack_from('<I',self.payload,48)[0]
        bad=bytearray(self.payload);bad[60+ns:62+ns]=bytes.fromhex('f0a1');bad_cases.append((bad,'UI glyph absent'))
        bad_cases.append((self.payload[:-1],'truncated UI package'))
        bad_cases.append((self.payload+b'X','UI package EOF'))
        for i,(payload,reason) in enumerate(bad_cases):
            path=self.out/f'negative-{i}.at1ui';path.write_bytes(payload)
            refused=subprocess.run([str(exe),str(ELF),str(path)],capture_output=True,text=True,timeout=30)
            self.assertNotEqual(refused.returncode,0)
            self.assertIn(reason,refused.stderr)
        (self.out/'native-refusals.json').write_text(json.dumps({'cases':[reason for _,reason in bad_cases],'pass':True},indent=2))


if __name__=='__main__':unittest.main()
