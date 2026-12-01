"""Japanese retail Help AOT geometry observer; no PLAYER or GPU launch."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import json
import os
import re
import shlex
import struct
import tempfile
import unittest

import test_native_ui_text as ui
from compile_campaign_targets import ui_catalog

CAMPAIGN = ui.PROJECT / 'localization/ru-campaign'
OWNER = (0x2ccc60, 0x2ccde4)
ITEM_SOURCE = (0x2c5d60, 0x2c5d80)
SKILL_SOURCE = (0x32a090, 0x32a0ac)
INTERNAL_ENTRIES = {'0073': OWNER[0], '0071': ITEM_SOURCE[0], '008A': SKILL_SOURCE[0]}
SPANS = {
    '0073': [OWNER],
    '0003': [(0x10e5ec, 0x10e79c), (0x10ecbc, 0x10ed04)],
    '0004': [(0x1138b4, 0x113900)],
    '0005': [(0x1147e8, 0x114a90), (0x114ccc, 0x114f44), (0x116510, 0x116588), (0x117164, 0x11724c), (0x117638, 0x117648)],
    '0006': [(0x118b58, 0x118b98), (0x118fe4, 0x119060)],
    '000C': [(0x130adc, 0x132e54), (0x132fec, 0x133ad0)],
    '0020': [(0x183e3c, 0x183e44)],
    '0071': [ITEM_SOURCE],
    '0075': [(0x2d7768, 0x2d77cc)],
    '0076': [(0x2d8b70, 0x2d8c94), (0x2d9204, 0x2d924c)],
    '008A': [SKILL_SOURCE],
    '00B5': [(0x3d6f50, 0x3d71a0), (0x3d7350, 0x3d7508)],
}


def c_label(pc):
    return f'L_{pc:08X}:'


def make_slices(folder, output):
    parts = [ui.ins.HELP_INCLUDE, '#include "at1_ui_text.hpp"\n#include "at1_text_layout.hpp"\n#include "units.hpp"\n#include <stdexcept>\n',
             'namespace gen { using namespace ps2; void help_text_packet(Cpu &); void help_icon_packet(Cpu &); void help_draw_begin(Cpu &);\n']
    refs = set()
    for unit, spans in SPANS.items():
        raw = (folder / f'unit_{unit}.cpp').read_text()
        if unit == '0005':
            raw = ui.ins.instrument_help(raw)
        body = ''
        for begin, end in spans:
            suffix = (f'{c_label(end)} c.pc = 0x1fff000u; return;\n' if (begin, end) in (OWNER, ITEM_SOURCE, SKILL_SOURCE) else
                      f'{c_label(end)} throw std::runtime_error("Help slice fallthrough {end:08x}");\n')
            start = raw.index(c_label(begin) + '\n')
            if (begin, end) == ITEM_SOURCE:
                # End after the config store, before the unrelated ability query.
                stop = raw.index('    c.budget -= 5;', raw.index(c_label(0x2c5d74), start))
            else:
                stop = raw.index(c_label(end) + '\n', start)
            fragment = raw[start:stop]
            if (begin, end) == SKILL_SOURCE:
                assert fragment.count('goto L_0032A0D0;') == 1
                fragment = fragment.replace('goto L_0032A0D0;', 'goto L_0032A0AC;', 1)
            body += fragment + suffix
        if unit == '000C':
            body = ui.ins.instrument_text_layout(body)
            for pc in ui.ins.HOOKS:
                label = c_label(pc) + '\n'
                body = body.replace(label, label + f'    if (ps2::at1_ui_text::observe(c, 0x{pc:08X}u)) return;\n', 1)
            for pc in (0x1321d4, 0x132cd8):
                old = f'if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;'
                if 'at1_ui_text::observe(' not in (ui.PROJECT / 'native/at1_text_overlay.cpp').read_text():
                    body = body.replace(old, old.replace('at1_text', 'at1_ui_text') + '\n    ' + old, 1)
            body = body.replace('L_00131C90:\n', 'L_00131C90:\n    help_text_packet(c);\n', 1)
            body = body.replace('L_0013233C:\n', 'L_0013233C:\n    help_draw_begin(c);\n', 1)
            body = body.replace('#include "at1_text_layout.hpp"\n', '', 1)
        if unit == '0005':
            body = body.replace('L_00114E00:\n', 'L_00114E00:\n    help_icon_packet(c);\n', 1)
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        cases = [(entry, label) for entry, label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', raw) if label in labels]
        if unit in INTERNAL_ENTRIES:
            # Enter the producer continuation after unrelated selector/chrome setup.
            cases.append(('65534', c_label(INTERNAL_ENTRIES[unit])[:-1]))
        if unit == '0003':
            # VRAM texture residency is not the measured geometry boundary.
            cases += [('92', 'cache_texture'), ('175', 'cache_texture')]
            body += ('cache_texture: if(c.r[31].w[0]!=0x1148a0 && c.r[31].w[0]!=0x114d7c) throw std::runtime_error("unexpected Help texture path"); '
                     'c.pc=c.r[31].w[0]; return;\n')
        found = re.search(r'const std::uint16_t entries_'+unit+r'\[4096\] = \{.*?\n\};', raw, re.S)
        if found is None:
            raise AssertionError(f'missing Help dispatch table for {unit}')
        table = found.group()
        parts += [table, f'\nvoid unit_{unit}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\ndispatch_entry: switch(entry){{\n',
                  ''.join(f'case {n}u: goto {label};\n' for n, label in cases),
                  f'default: throw std::runtime_error("unexecuted Help unit {unit} entry " + std::to_string(entry));}}\n', body, '}\n']
        refs.update(re.findall(r'\bunit_([0-9A-F]{4})\(c,', body))
    for unit in refs - SPANS.keys():
        if unit == '0001':
            parts.append('void help_flush(Cpu &, unsigned);\nvoid unit_0001(Cpu &c,std::uint32_t entry,std::uint32_t){help_flush(c,entry);}\n')
        else:
            parts.append(f'void unit_{unit}(Cpu&,std::uint32_t e,std::uint32_t){{throw std::runtime_error("unexecuted Help callee {unit} " + std::to_string(e));}}\n')
    parts += ['}\nnamespace ps2 { void dispatch(Cpu &c,std::uint32_t,std::uint32_t depth){switch(c.pc&~0x3fffu){\n']
    for unit in SPANS:
        base = 0x100000 + int(unit, 16) * 0x4000
        entry = f'gen::entries_{unit}[(c.pc-0x{base:x})>>2]'
        if unit in INTERNAL_ENTRIES:
            entry = f'c.pc==0x{INTERNAL_ENTRIES[unit]:x}?65534u:{entry}'
        parts.append(f'case 0x{base:x}: gen::unit_{unit}(c,{entry},depth);return;\n')
    parts += ['default: throw std::runtime_error("unexecuted Help dispatch " + std::to_string(c.pc));}}}\n']
    output.write_text(''.join(parts))


def compile_fixture(elf, output, *, descriptions=False):
    art = {
        ptr - 0xff000 for rr in range(0x792280, 0x793e50, 80) for n in range(9)
        for ptr, im in [struct.unpack_from('<Ih', elf, rr + 8 + n * 8)] if ptr and im >= 0
    }
    if len(art) != 108:
        raise AssertionError('retail illustrated Help page census')
    pages = {
        ptr - 0xff000 for rr in range(0x792280, 0x793e50, 80) for n in range(9)
        for ptr, in [struct.unpack_from('<I', elf, rr + 8 + n * 8)] if ptr
    }
    if len(pages) != 201:
        raise AssertionError('retail complete Help page census')
    if descriptions:
        pages = {0x8c52d8, 0x8c5f98, 0x8a3600}
    targets = json.loads((CAMPAIGN / 'ui.targets.json').read_bytes())
    targets['targets'] = {key: row for key, row in targets['targets'].items()
                          if int(key.rsplit('/', 1)[1], 16) in pages}
    if len(targets['targets']) != len(pages):
        raise AssertionError('authored complete Help page coverage drift')
    # Reconstruct originals from the exact ELF; the public compiler authenticates
    # every target's source hash and protected controls before package assembly.
    catalog = ui_catalog(elf, targets)
    package, _ = ui.comp.compile_package(elf, catalog)
    output.write_bytes(package)


class HelpGeometryTest(unittest.TestCase):
    @unittest.skipUnless(ui.ELF is not None and ui.ELF.is_file()
                         and ((ui.GENERATED is not None and ui.GENERATED.is_dir()) or os.environ.get('AT1_GENERATED')),
                         'verified retail ELF and text-stage or raw AOT required')
    def test_retail_help_draw(self):
        with tempfile.TemporaryDirectory(prefix='help-layout-', dir=os.environ.get('AGENT_OUT_DIR')) as directory:
            out = Path(directory)
            elf = ui.ELF.read_bytes()
            ui.ins.PROFILE.validate(elf)
            generated = ui.GENERATED
            if os.environ.get('AT1_GENERATED') and not os.environ.get('AT1_WIDE_GENERATED'):
                import instrument_text_units as text
                raw = Path(os.environ['AT1_GENERATED'])
                generated = Path(os.environ.get('AT1_PORTABLE_TEXT_STAGE', out/'text-stage'))
                if not (generated/'at1-text-instrumentation.json').is_file():
                    text.instrument(raw, generated, ui.ELF, text.snapshot(raw, ui.ELF))
            sources = {f'unit_{unit}.cpp': (generated/f'unit_{unit}.cpp').read_text() for unit, *_ in ui.ins.HELP_AOT}
            sources['unit_000C.cpp'] = (generated/'unit_000C.cpp').read_text()
            ui.ins.validate_help(sources, ui.ins.PROFILE.validate(elf))
            list_unit = sources['unit_0005.cpp']
            instrumented = ui.ins.instrument_native_list(list_unit)
            self.assertEqual(ui.ins.native_list_original(instrumented), list_unit)
            changed = instrumented.replace('c.r[29].w[0] + 464u);\n        c.r[31]',
                                           'c.r[29].w[0] + 656u);\n        c.r[31]', 1)
            self.assertNotEqual(changed, instrumented)
            with self.assertRaisesRegex(ValueError, 'Help inverse seam drift'):
                ui.ins.native_list_original(changed)
            slices, package, executable = out/'help.cpp', out/'help.at1ui', out/'help-cpu'
            descriptions = out/'descriptions.at1ui'
            make_slices(generated, slices)
            compile_fixture(elf, package)
            compile_fixture(elf, descriptions, descriptions=True)
            heap = ['-DUI_TEST_CORE_HAS_SHARED_HEAP'] if 'bool reserve_external_text_blob(' in (ui.PROJECT/'native/at1_text_overlay.cpp').read_text() else []
            ui.command([*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-O1', '-w', '-ffunction-sections', '-fdata-sections', *heap,
                        '-I', ui.PROJECT/'native', '-I', ui.RUNTIME, '-I', generated,
                        ui.PROJECT/'tests/ui/native_help_layout_cpu.cpp',
                        ui.PROJECT/'native/at1_name_text.cpp', ui.PROJECT/'native/at1_story_controls.cpp',
                        ui.PROJECT/'native/at1_input_prompts.cpp', slices, '-Wl,--gc-sections', '-o', executable])
            print(ui.command([executable, ui.ELF, package]).stdout, end='')
            print(ui.command([executable, ui.ELF, package, 'wide']).stdout, end='')
            print(ui.command([executable, ui.ELF, descriptions, 'descriptions']).stdout, end='')


if __name__ == '__main__':
    unittest.main()
