"""Story compiler + actual retail AOT control witnesses (no game/GS).
Run via scripts/agent-storage; all generated data stays under AGENT_OUT_DIR.
"""
from __future__ import annotations
import copy
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import unittest
from retail_test_inputs import private_path

PROJECT = Path(__file__).resolve().parents[1]
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
GENERATED = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_GENERATED')
RETAIL_FILES = private_path('retail-files', 'AT1_RETAIL_FILES')
CATALOG = private_path('localization/retail-catalog.json', 'AT1_RETAIL_CATALOG')
OPENING_OVERLAY = private_path('localization/ru-opening/delivery/opening-ru.overlay.json', 'AT1_OPENING_OVERLAY')
RUNTIME = PROJECT/'upstream/runtime/runtime/include'
sys.path.insert(0, str(PROJECT/'tools'))
import compile_native_text_overlay as comp


def command(args):
    result = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=180)
    if result.returncode:
        raise AssertionError(f'{args}\n{result.stdout}\n{result.stderr}')
    return result


def make_slices(output):
    # Real classifier/control, measure, ordinary draw and glyph-batch writer.
    # Raw fixtures get the two production metric hooks; retained text fixtures
    # may already contain them. Unselected work is a trap, never a fake draw.
    spans = {'000C': [(0x130adc, 0x130c1c), (0x131440, 0x1315f0),
                      (0x131a8c, 0x131b38), (0x131c2c, 0x13233c),
                      (0x1326a0, 0x132714), (0x132af0, 0x132e54),
                      (0x132fec, 0x133ad0)],
             '00B5': [(0x3d7064, 0x3d71a0), (0x3d7350, 0x3d7508)]}
    parts = ['#include "units.hpp"\n#include "at1_text_overlay.hpp"\n#include <stdexcept>\nnamespace gen { using namespace ps2;\n']
    refs = set()
    receipt = {}
    for unit, ranges in spans.items():
        source = (GENERATED/f'unit_{unit}.cpp').read_text()
        labels = list(re.finditer(r'^L_([0-9A-F]{8}):', source, re.M))
        body = ''
        for lo, hi in ranges:
            start = next(m.start() for m in labels if int(m[1], 16) == lo)
            end = next(m.start() for m in labels if int(m[1], 16) >= hi)
            raw = source[start:end]
            receipt[f'{unit}:{lo:08x}-{hi:08x}'] = hashlib.sha256(raw.encode()).hexdigest()
            for pc in (0x1321d4, 0x132cd8):
                label = f'L_{pc:08X}:\n'
                hook = f'    if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;\n'
                if label in raw and label + hook not in raw:
                    raw = raw.replace(label, label + hook, 1)
            body += raw + '    throw std::runtime_error("unexecuted story native fallthrough");\n'
        included = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        cases = [(n, label) for n, label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', source) if label in included]
        table = re.search(r'const std::uint16_t entries_'+unit+r'\[4096\] = \{.*?\n\};', source, re.S)[0]
        parts += [table, f'\nvoid unit_{unit}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\ndispatch_entry:\nswitch(entry){{\n',
                  ''.join(f'case {n}u: goto {label};\n' for n, label in cases),
                  'default: throw std::runtime_error("unexecuted story native edge");}\n', body, '}\n']
        refs.update(re.findall(r'\bunit_([0-9A-F]{4})\(c,', body))
    for unit in refs-spans.keys():
        parts += [f'void unit_{unit}(Cpu&,std::uint32_t,std::uint32_t){{throw std::runtime_error("unexecuted story callee {unit}");}}\n']
    parts += ['}\nnamespace ps2 { void dispatch(Cpu &c,std::uint32_t,std::uint32_t depth){switch(c.pc&~0x3fffu){\n']
    for unit, base in [('000C', 0x130000), ('00B5', 0x3d4000)]:
        parts += [f'case 0x{base:x}: gen::unit_{unit}(c,gen::entries_{unit}[(c.pc-0x{base:x})>>2],depth);return;\n']
    parts += ['default: throw std::runtime_error("unexecuted story dispatch");}}}\n']
    output.write_text(''.join(parts))
    return receipt


class LayoutTests(unittest.TestCase):
    def test_closed_control_domain_and_capacity(self):
        pair = 'А'.encode('cp932')
        for raw in (b'IM00', b'IM02', b'IM03', b'IM22', b'IM23', b'VB15', b'CS30', b'1X', b'SC15', b'SC25', b'SC30', b'SC50'):
            with self.assertRaisesRegex(ValueError, 'unsupported'):
                comp.layout(raw+b'\0', 13)
            comp.layout(raw+b'\0', 13, 3)
        for raw in (b'IM01', b'IM07', b'IM21', b'IM24', b'IM0', b'VB16', b'VB', b'CS31', b'SC0', b'SC26', b'SC3a',
                    b'2X', b'HX', b'F0', b'#0abc#', b'ABC', b'30', b'CS'):
            with self.assertRaisesRegex(ValueError, 'unsupported'):
                comp.layout(raw+b'\0', 13, 3)
        self.assertEqual(comp.layout(pair*255+b'IM00\0', 255, 3)['glyphs'], 255)
        for raw in (pair*256+b'\0', b'CS30'+pair*254+b'\0'):
            with self.assertRaisesRegex(ValueError, '255'):
                comp.layout(raw, 255, 3)
        with self.assertRaisesRegex(ValueError, 'line capacity'):
            comp.layout(b'CR'*20+b'\0', 255, 3)
        # IM is neither a glyph nor an immediate wrap. Width/D is truncated.
        self.assertEqual(comp.layout(b'IM00'+pair+b'\0', 2, 3, d=352)['max_line_index'], 0)
        self.assertEqual(comp.layout(b'IM00'+pair+b'\0', 2, 3, d=160)['max_line_index'], 1)
        self.assertEqual(comp.layout(b'IM02IM22IM23'+pair+b'\0', 4, 3, d=320)['max_line_index'], 1)
        self.assertEqual(comp.layout(b'IM00'+pair+b'\0', 2, 3, d=160, scale_x=50)['max_line_index'], 1)
        self.assertEqual(comp.layout(b'IM00'+pair+b'\0', 3, 3, d=160, scale_x=50)['max_line_index'], 0)
        self.assertEqual(comp.layout(b'1XIM00'+pair+b'\0', 3, 3, d=160, scale_x=50)['max_line_index'], 1)
        self.assertEqual(comp.layout(b'CS30'+pair+b'1X\0', 255, 3)['glyphs'], 3)
        for token, percent in ((b'SC15', 65), (b'SC25', 115), (b'SC30', 150), (b'SC50', 250)):
            self.assertEqual(comp.story_control(token, version=3), ('scale', 4, percent))
            with self.assertRaisesRegex(ValueError, 'unsupported'):
                comp.story_control(token, version=4)  # internal UI grammar is not a story wire version
        # Native image columns are floor(floor(W*localX/100)/D), ordinary
        # columns ignore scale. CR retains scale and 1X resets it.
        self.assertEqual(comp.layout(b'SC50CRIM00'+pair+b'\0', 3, 3)['max_line_index'], 2)
        self.assertEqual(comp.layout(b'SC50CR1XIM00'+pair+b'\0', 3, 3)['max_line_index'], 1)
        for token, advance in comp.STORY_ALT_ADVANCES.items():
            self.assertEqual(comp.story_control(token+pair+b'\0', version=3), ('alternate_font', len(token), advance))
            self.assertEqual(comp.layout(b'SC15'+token+pair+b'\0', 255, 3)['glyphs'], 1)
            with self.assertRaisesRegex(ValueError, 'unsupported'):
                comp.layout(token+b'CR'+pair+b'\0', 13, 3)
        # Truncated/embedded NUL and invalid pair still refuse.
        for raw in (b'', b'CR', b'CR\0CR\0', b'\x81\0', b'\x81\x7f\0'):
            with self.assertRaises(ValueError): comp.layout(raw, 13, 3)


@unittest.skipUnless(GENERATED is not None and GENERATED.is_dir() and RETAIL_FILES is not None
    and all(path is not None and path.is_file() for path in (
        ELF, CATALOG, OPENING_OVERLAY, RETAIL_FILES/'SLPS_256.04', RETAIL_FILES/'RPK.BIN')),
    'exact retail AOT, source ELF/RPK, catalog and opening overlay required')
class RetailTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = Path(os.environ['AGENT_OUT_DIR'])/'story-controls'
        cls.out.mkdir(exist_ok=True)
        cls.catalog = comp.load_json(CATALOG)
        cls.overlay = comp.load_json(OPENING_OVERLAY)
        cls.rows = {r['id']: r for r in cls.catalog['records']}
        elf = ELF.read_bytes()
        if hashlib.sha256(elf).hexdigest() != comp.BINDING['elf_sha256']:
            raise AssertionError('actual retail ELF binding drift')
        cls.font = comp.font_pairs(elf)

    def test_complete_opening_package_and_source_guards(self):
        before = copy.deepcopy(self.overlay)
        self.assertEqual(len(self.overlay['targets']), 1405)
        rejected_v2, noops = [], []
        lowered = {}
        for key, target in self.overlay['targets'].items():
            source = self.rows[key]['segments']
            if source == target['segments']:
                noops.append(key)
            try:
                old = comp.lower(source, target['segments'], self.font)
            except ValueError:
                rejected_v2.append(key)
            else:
                self.assertEqual(comp.lower(source, target['segments'], self.font, 3), old)
            if source != target['segments']:
                lowered[key] = comp.lower(source, target['segments'], self.font, 3)
        self.assertEqual(len(rejected_v2), 12)
        self.assertEqual(noops, ['Event/1.evd:dialogue/0'])
        special = 'Event/30.evd:dialogue/16'
        self.assertEqual(lowered[special], b'VB15CS30'+b''.join(comp.VIRTUAL_ASCII[ch] if ch in comp.VIRTUAL_ASCII else ch.encode('cp932') for ch in 'Быть не может!')+b'1X\0')
        source = comp.resources.Source(RETAIL_FILES)
        payload = comp.compile_package(source, self.catalog, self.overlay, 3)
        self.assertEqual(payload[:8], comp.V3_MAGIC)
        self.assertEqual(payload[-32:], hashlib.sha256(payload[:-32]).digest())
        self.assertEqual(struct.unpack_from('<I', payload, 104)[0], 1404)
        cursor = 108
        seen = set()
        counts = {'dialogue': 0, 'choice': 0}
        while cursor < len(payload)-32:
            event, ordinal, offset, ns, nt, ne = struct.unpack_from('<6I', payload, cursor)
            resource_hash, source_hash = payload[cursor+24:cursor+56], payload[cursor+56:cursor+88]
            evd = payload[cursor+88:cursor+88+ne]
            translated = payload[cursor+88+ne:cursor+88+ne+nt]
            kind = 'choice' if ordinal & 0x80000000 else 'dialogue'
            suffix = f'choice/{(ordinal>>16)&0x7fff}/{ordinal&0xffff}' if kind == 'choice' else f'dialogue/{ordinal}'
            key = f'Event/{event}.evd:{suffix}'
            self.assertNotIn(key, seen); seen.add(key); counts[kind] += 1
            self.assertEqual(hashlib.sha256(evd).digest(), resource_hash)
            self.assertEqual(hashlib.sha256(evd[offset:offset+ns]).digest(), source_hash)
            self.assertEqual(translated, lowered[key])
            self.assertEqual(evd[offset:offset+ns].hex(), self.rows[key]['raw_hex'])
            cursor += 88+ne+nt
        self.assertEqual(cursor, len(payload)-32)
        self.assertEqual(counts, {'dialogue': 1256, 'choice': 148})
        self.assertEqual(seen, set(lowered))
        self.assertEqual(self.overlay, before)  # no editorial mutation
        # Protect omissions too: a corrupt no-op catalog row must not disappear
        # before the actual original EVD source has authenticated its fields.
        bad = copy.deepcopy(self.catalog)
        next(r for r in bad['records'] if r['id'] == noops[0])['header_words'][0] ^= 1
        only_noop = {**self.overlay, 'targets': {noops[0]: self.overlay['targets'][noops[0]]}}
        with self.assertRaisesRegex(ValueError, 'source bytes drift'):
            comp.compile_package(source, bad, only_noop, 3)
        bad_source = copy.copy(source); bad_source.binding = {**source.binding, 'elf_sha256': '0'*64}
        with self.assertRaisesRegex(ValueError, 'binding'):
            comp.compile_package(bad_source, self.catalog, only_noop, 3)
        # No admission of editorial control changes, font banks or new Unicode.
        segments = self.rows[special]['segments']
        for mutated in (
            [dict(s, hex='53433330') if s.get('hex') == '5642313543533330' else s for s in segments],
            list(reversed(segments)),
        ):
            with self.assertRaises(ValueError): comp.lower(segments, mutated, self.font, 3)
        for raw in ('F0', '#0abc#'):
            seg = [{'kind': 'opaque_ascii', 'hex': raw.encode().hex()}]
            with self.assertRaisesRegex(ValueError, 'F/#'): comp.lower(seg, seg, self.font, 3)
        with self.assertRaisesRegex(ValueError, 'reserved'):
            comp.lower([{'kind': 'text', 'text': 'А'}], [{'kind': 'text', 'text': '\ue000'}], self.font, 3)
        report = {'requested': 1405, 'translated_dialogues': 1256, 'translated_choices': 148,
                  'original_noop_credits': noops, 'v2_pilot_rejections': rejected_v2,
                  'v3_unresolved_rejections': 0, 'bytes': len(payload),
                  'sha256': hashlib.sha256(payload).hexdigest(), 'source_binding': source.binding}
        (self.out/'coverage.json').write_text(json.dumps(report, indent=2))
        print(json.dumps({k: v for k, v in report.items() if k not in ('source_binding', 'v2_pilot_rejections')}))

    def test_token_helper_and_actual_native_handlers(self):
        slices = self.out/'story-slices.cpp'
        receipt = make_slices(slices)
        exe = self.out/'story-native'
        command(['clang++', '-std=c++20', '-O1', '-w', '-ffunction-sections', '-fdata-sections',
                 '-I', PROJECT/'native', '-I', RUNTIME, '-I', GENERATED,
                 PROJECT/'tests/fixtures/native_story_controls_test.cpp',
                 *(PROJECT/'native'/name for name in ('at1_story_controls.cpp', 'at1_font_raster.cpp',
                      'at1_ui_text.cpp', 'at1_name_text.cpp')),
                 slices, '-Wl,--gc-sections', '-o', exe])
        result = command([exe, ELF])
        (self.out/'native-result.txt').write_text(result.stdout+result.stderr)
        (self.out/'source-receipt.json').write_text(json.dumps(receipt, indent=2))
        print(result.stdout)


if __name__ == '__main__': unittest.main()
