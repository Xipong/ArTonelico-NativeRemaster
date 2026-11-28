"""Bounded #0/#1 CPU cross-check against retail AOT. Run through agent-storage."""
from __future__ import annotations

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))


import hashlib
import json
import os
import re
import subprocess
import unittest

PROJECT = Path(__file__).resolve().parents[2]
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
ELF = Path(os.environ.get('AT1_ELF', PRIVATE/'retail-files/SLPS_256.04'))
GENERATED = Path(os.environ.get('AT1_GENERATED', PRIVATE/'generated/retail-2f0a3fe2-text-ascii'))
RUNTIME = PROJECT/'upstream/runtime/runtime/include'
sys.path.insert(0, str(PROJECT/'tools'))
from artonelico_resources import parse_evd, read_elf_index  # pyright: ignore[reportMissingImports]


def slices(output):
    spans = {
        '000C': [(0x130adc, 0x130c1c), (0x131a8c, 0x131b38), (0x132218, 0x13233c),
                 (0x1326a0, 0x132714), (0x132af0, 0x132e54), (0x132fec, 0x133ad0)],
        '0004': [(0x112afc, 0x112b9c), (0x113700, 0x113784)],
        '0006': [(0x1199e4, 0x119a54), (0x11a22c, 0x11a3dc)],
        '00B5': [(0x3d5b7c, 0x3d5c40), (0x3d7064, 0x3d71a0), (0x3d7350, 0x3d76c8)],
    }
    parts = ['#include "units.hpp"\n#include "at1_text_overlay.hpp"\n#include <stdexcept>\n'
             'namespace gen { using namespace ps2;\n']
    refs = set()
    for unit, ranges in spans.items():
        src = (GENERATED/f'unit_{unit}.cpp').read_text()
        labels = list(re.finditer(r'^L_([0-9A-F]{8}):', src, re.M))
        body = ''
        for lo, hi in ranges:
            start = next(m.start() for m in labels if int(m[1], 16) == lo)
            end = next(m.start() for m in labels if int(m[1], 16) >= hi)
            body += src[start:end] + 'throw std::runtime_error("omitted AOT fallthrough");\n'
        included = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        for label in set(re.findall(r'goto (L_[0-9A-F]+);', body)) - included:
            body += f'{label}: throw std::runtime_error("omitted AOT branch {label}");\n'
        cases = [(n, label) for n, label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', src)
                 if label in included]
        table = re.search(r'const std::uint16_t entries_'+unit+r'\[4096\] = \{.*?\n\};', src, re.S)
        if table is None:
            raise AssertionError(f'AOT dispatch table missing: {unit}')
        parts += [table[0],
                  f'\nvoid unit_{unit}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\ndispatch_entry:\nswitch(entry){{\n',
                  ''.join(f'case {n}u: goto {label};\n' for n, label in cases),
                  'default: throw std::runtime_error("omitted AOT entry");}\n', body, '}\n']
        refs.update(re.findall(r'\bunit_([0-9A-F]{4})\(c,', body))
    for unit in sorted(refs-spans.keys()):
        parts.append(f'void unit_{unit}(Cpu&,std::uint32_t,std::uint32_t){{throw std::runtime_error("omitted AOT callee {unit}");}}\n')
    parts += ['}\nnamespace ps2 { void dispatch(Cpu &c,std::uint32_t,std::uint32_t depth){switch(c.pc&~0x3fffu){\n']
    for unit in spans:
        base = 0x100000 + int(unit, 16)*0x4000
        parts += [f'case 0x{base:x}: gen::unit_{unit}(c,gen::entries_{unit}[(c.pc-0x{base:x})>>2],depth);return;\n']
    parts += ['default: throw std::runtime_error("omitted AOT dispatch");}}}\n']
    output.write_text(''.join(parts))


def rows(elf):
    catalog = (PRIVATE/'localization/retail-catalog.json').read_bytes()
    assert hashlib.sha256(catalog).hexdigest() == '5638d3e85e96e155e94bb962d2510c02e588a1c77b2298c0b68421117146f12c'
    source = {r['id']: r for r in json.loads(catalog)['records']}
    rpk = PRIVATE/'retail-files/RPK.BIN'
    entries = {e.name: e for e in read_elf_index(elf, rpk.stat().st_size, None)}
    with rpk.open('rb') as stream:
        for event, ordinal in [(584, 9), (586, 6), (697, 8), (699, 4)]:
            member, key = f'Event/{event}.evd', f'dialogue/{ordinal}'
            e = entries[member]
            stream.seek(e.offset)
            raw = stream.read(e.size)
            bound = source[f'{member}:{key}']
            assert hashlib.sha256(raw).hexdigest() == bound['resource_sha256']
            record = next(r for r in parse_evd(raw).records if r.key == key)
            assert record.raw.hex() == bound['raw_hex']
            yield f'{member}:{key}', record.raw
    for offset in (0x932930, 0x933850, 0x930cc0):
        yield f'ELF:{offset:08x}', elf[offset:elf.index(0, offset)+1]


class LegacyFontTests(unittest.TestCase):
    def test_runtime_source_ownership(self):
        name = 'at1_story_controls.hpp'
        self.assertTrue((PROJECT/'native'/name).is_file())
        self.assertFalse((RUNTIME/name).exists())
        self.assertIn('${AT1_NATIVE_SOURCE_DIR}/' + name,
                      (RUNTIME.parent.parent/'CMakeLists.txt').read_text())
        self.assertFalse((RUNTIME.parent/'src/at1_story_controls.cpp').exists())
        self.assertIn('${AT1_NATIVE_SOURCE_DIR}/at1_story_controls.cpp',
                      (RUNTIME.parent.parent/'CMakeLists.txt').read_text())

    @unittest.skipUnless(ELF.is_file() and GENERATED.is_dir()
                         and (PRIVATE/'localization/retail-catalog.json').is_file()
                         and (PRIVATE/'retail-files/RPK.BIN').is_file(),
                         'exact retail AOT, catalog and RPK inputs required')
    def test_retail_source_and_aot(self):
        from test_native_story_controls import command
        elf = ELF.read_bytes()
        self.assertEqual(hashlib.sha256(elf).hexdigest(), '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
        out = Path(os.environ['AGENT_OUT_DIR'])/'legacy-font'
        out.mkdir()
        fixture = out/'cases.tsv'
        fixture.write_text(''.join(f'{key}\t{raw.hex()}\n' for key, raw in rows(elf)))
        generated = out/'slices.cpp'
        slices(generated)
        exe = out/'legacy-font'
        command(['clang++', '-std=c++20', '-O1', '-w', '-ffunction-sections', '-fdata-sections',
                 '-I', PROJECT/'native', '-I', RUNTIME, '-I', GENERATED, PROJECT/'tests/ui/native_legacy_font_cpu.cpp',
                 PROJECT/'native/at1_story_controls.cpp', generated, '-Wl,--gc-sections', '-o', exe])
        result = command([exe, ELF, fixture])
        print(result.stdout)


if __name__ == '__main__':
    unittest.main()
