"""Japanese retail Help AOT geometry observer; no PLAYER or GPU launch."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import json
import os
import shlex
import struct
import tempfile
import unittest

import test_native_ui_text as ui
from native_fixture_build import runtime_core
from aot_slices import external_stubs, unit_source
from compile_campaign_targets import ui_catalog
from native_compilation_fixture import compile_until, assert_raw_mutations_rejected
from ui_source_oracle import write_ui_text_fixture

CAMPAIGN = ui.PROJECT / 'localization/ru-campaign'
OWNER = (0x2ccc60, 0x2ccde4)
ITEM_SOURCE = (0x2c5d60, 0x2c5d80)
SKILL_SOURCE = (0x32a090, 0x32a0ac)
DETAIL_SOURCE = (0x31dc3c, 0x31dc64)
FOOTER_SOURCE = (0x2c55a8, 0x2c55c8)
INTERNAL_ENTRIES = {'0073': OWNER[0], '0071': ITEM_SOURCE[0], '008A': SKILL_SOURCE[0], '0087': DETAIL_SOURCE[0]}
SPANS = {
    '0073': [OWNER],
    '0003': [(0x10e5ec, 0x10e79c), (0x10ecbc, 0x10ed04)],
    '0004': [(0x1138b4, 0x113900)],
    '0005': [(0x1147e8, 0x114a90), (0x114ccc, 0x114f44), (0x116510, 0x116588), (0x117164, 0x117358), (0x117638, 0x117648)],
    '0006': [(0x118b58, 0x118b98), (0x118fe4, 0x119060)],
    '000C': [(0x130adc, 0x132e54), (0x132fec, 0x133ad0)],
    '0020': [(0x183e3c, 0x183e44)],
    '0071': [ITEM_SOURCE, FOOTER_SOURCE],
    '0075': [(0x2d7768, 0x2d77cc)],
    '0076': [(0x2d8b70, 0x2d8dd4), (0x2d9204, 0x2d924c)],
    '008A': [SKILL_SOURCE],
    '0087': [DETAIL_SOURCE],
    '00B5': [(0x3d6f50, 0x3d71a0), (0x3d7350, 0x3d7508)],
}


def c_label(pc):
    return f'L_{pc:08X}:'


def make_slices(folder, output):
    parts = ['#include "at1_ui_bindings.hpp"\n', '#include "at1_ui_text.hpp"\n#include "at1_text_layout.hpp"\n#include "units.hpp"\n#include <stdexcept>\n',
             'namespace gen { using namespace ps2; void help_text_packet(Cpu &); void help_icon_packet(Cpu &); void help_draw_begin(Cpu &);\n']
    units = {}
    for unit, spans in SPANS.items():
        raw = (folder / f'unit_{unit}.cpp').read_text()
        body = ''
        for begin, end in spans:
            suffix = (f'{c_label(end)} c.pc = 0x1fff000u; return;\n' if (begin, end) in (OWNER, ITEM_SOURCE, SKILL_SOURCE, DETAIL_SOURCE, FOOTER_SOURCE) else
                      f'{c_label(end)} throw std::runtime_error("Help slice fallthrough {end:08x}");\n')
            start = raw.index(c_label(begin) + '\n')
            if (begin, end) == ITEM_SOURCE:
                # End after the config store, before the unrelated ability query.
                stop = raw.index('    c.budget -= 5;', raw.index(c_label(0x2c5d74), start))
            elif (begin, end) == DETAIL_SOURCE:
                stop = raw.index('    c.budget -= 6;', raw.index(c_label(0x31dc4c), start))
            else:
                stop = raw.index(c_label(end) + '\n', start)
            fragment = raw[start:stop]
            if (begin, end) == SKILL_SOURCE:
                assert fragment.count('goto L_0032A0D0;') == 1
                fragment = fragment.replace('goto L_0032A0D0;', 'goto L_0032A0AC;', 1)
            body += fragment + suffix
        if unit == '000C':
            body = body.replace('L_00131C90:\n', 'L_00131C90:\n    help_text_packet(c);\n', 1)
            body = body.replace('L_0013233C:\n', 'L_0013233C:\n    help_draw_begin(c);\n', 1)
            body = body.replace('#include "at1_text_layout.hpp"\n', '', 1)
        if unit == '0005':
            body = body.replace('L_00114E00:\n', 'L_00114E00:\n    help_icon_packet(c);\n', 1)
        extra_entries = []
        if unit in INTERNAL_ENTRIES:
            # Enter the producer continuation after unrelated selector/chrome setup.
            extra_entries.append(('65534', c_label(INTERNAL_ENTRIES[unit])[:-1]))
        if unit == '0071':
            extra_entries.append(('65533', c_label(FOOTER_SOURCE[0])[:-1]))
        if unit == '0003':
            # VRAM texture residency is not the measured geometry boundary.
            extra_entries += [('92', 'cache_texture'), ('175', 'cache_texture')]
            body += ('cache_texture: if(c.r[31].w[0]!=0x1148a0 && c.r[31].w[0]!=0x114d7c) throw std::runtime_error("unexpected Help texture path"); '
                     'c.pc=c.r[31].w[0]; return;\n')
        units[unit] = unit_source(raw, unit, body, extra_entries=extra_entries)
    parts.extend(units.values())
    parts += [external_stubs(units, provided={'0001'}),
              'void help_flush(Cpu &, unsigned);\nvoid unit_0001(Cpu &c,std::uint32_t entry,std::uint32_t){help_flush(c,entry);}\n']
    parts += ['}\nnamespace ps2 { void dispatch(Cpu &c,std::uint32_t,std::uint32_t depth){switch(c.pc&~0x3fffu){\n']
    for unit in SPANS:
        base = 0x100000 + int(unit, 16) * 0x4000
        entry = f'gen::entries_{unit}[(c.pc-0x{base:x})>>2]'
        if unit in INTERNAL_ENTRIES:
            entry = f'c.pc==0x{INTERNAL_ENTRIES[unit]:x}?65534u:{entry}'
        if unit == "0071":
            entry = f"c.pc==0x{FOOTER_SOURCE[0]:x}?65533u:{entry}"
        parts.append(f'case 0x{base:x}: gen::unit_{unit}(c,{entry},depth);return;\n')
    parts += ['default: throw std::runtime_error("unexecuted Help dispatch " + std::to_string(c.pc));}}}\n']
    output.write_text(''.join(parts))


def compile_fixture(elf, output, *, descriptions=False, profiles=False, details=False):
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
        # Include the three formerly overflowing equipment and synthesis notes.
        pages = {0x8c52d8, 0x8c5f98, 0x8a3600, 0x8c3578, 0x8c51c8, 0x8c2650}
    if details:
        pages = {struct.unpack_from("<I", elf, 0x7056c8 - 0xff000 + 68*i + 64)[0]-0xff000 for i in range(340)}
        assert len(pages)==335
        # The six-row crystal list and both detail cards share the same 340 records.
        pages.update(struct.unpack_from('<I', elf, 0x7056c8 - 0xff000 + 68*i)[0]-0xff000 for i in range(340))
        pages.add(0x84e440)  # Quality, immediately followed by stars in compact panels.
        # Item-sheet naming credit and both revealed/unknown long recipe titles.
        pages.update((0x84e460, 0x8c4780, 0x8c4a50, 0x8c4a60, 0x8c4e58))
        # Song selector: two ordinary rows and the longest titles beside N / M.
        pages.update((0x8bade0, 0x8bc4d8, 0x8bc650, 0x8bd3f0))
        # A selected carousel card takes the 2D Type-15 path, not 12c2a4.
        pages.update(struct.unpack_from('<I',elf,va-0xff000)[0]-0xff000
                     for va in (0x844418+20*4,0x42b1c0+24,0x711d90+3*112))
        pages.update(struct.unpack_from('<I',elf,base-0xff000+(id-start)*stride+field)[0]-0xff000
                     for base,start,stride,field,id in ((0x711d90,0,112,108,9),(0x711d90,0,112,108,13),
                         (0x70f088,119,64,60,138),(0x70f088,119,64,60,140)))
        pages.update(p-0xff000 for p in (0xa5fc10,0xa5fc48,0xa5fc60,0xa5fcc0,0xa5fd08,0xa5fd50,0xa5fd98))
        # Collection: all synthesis card titles, the naming label and all eight authors.
        pages.update(struct.unpack_from('<I',elf,va-0xff000)[0]-0xff000
                     for va in (*range(0x6eab24,0x6eb1d8,16),0x436b60+24,*range(0x6f2028,0x6f2048,4)))
    if profiles:
        # Keep every version, including short early entries and late route
        # variants with explicit line breaks. The retail tables are the oracle.
        pages = {0x84e388, 0x84e3b8, 0x84e3d8, 0x84e3e0}
        for actor in range(8):
            row = struct.unpack_from('<7I', elf, 0x890be8 - 0xff000 + actor * 28)
            pages.update(pointer - 0xff000 for pointer in [row[0], row[2], *row[4:]])
        for i in range(43):
            _, _, pointer = struct.unpack_from('<3I', elf, 0x890cc8 - 0xff000 + 12*i)
            pages.add(pointer - 0xff000)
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
            raw = Path(os.environ.get('AT1_GENERATED', ui.GENERATED))
            generated = out/'native-ui'
            metadata = write_ui_text_fixture(generated,raw=raw,elf=ui.ELF)
            self.assertEqual(metadata['hooks']['001171BC']['result'], 'call_true:00132AF0:001171BC')
            stock = (raw/'unit_0005.cpp').read_bytes()
            assert_raw_mutations_rejected(out,[('unit_0005.cpp',stock+b'\n')],raw=raw,elf=ui.ELF)
            slices, package, executable = out/'help.cpp', out/'help.at1ui', out/'help-cpu'
            descriptions = out/'descriptions.at1ui'
            profiles = out/'profiles.at1ui'
            details = out/'details.at1ui'
            compile_fixture(elf, details, details=True)
            compile_fixture(elf, profiles, profiles=True)
            make_slices(generated, slices)
            compile_fixture(elf, package)
            compile_fixture(elf, descriptions, descriptions=True)
            ui.command([*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-O1', '-w', '-ffunction-sections', '-fdata-sections',
                         '-I', ui.PROJECT/'native', '-I', ui.RUNTIME, '-I', generated, '-I', runtime_core()/'runtime/include',
                        ui.PROJECT/'tests/ui/native_help_layout_cpu.cpp',
                        *ui.ui_text_sources(ui.PROJECT),
                        ui.PROJECT/'native/at1_name_text.cpp', ui.PROJECT/'native/at1_story_controls.cpp',
                        ui.PROJECT/'native/at1_input_prompts.cpp', slices, '-Wl,--gc-sections', '-o', executable])
            print(ui.command([executable, ui.ELF, package]).stdout, end='')
            print(ui.command([executable, ui.ELF, package, 'wide']).stdout, end='')
            print(ui.command([executable, ui.ELF, descriptions, 'descriptions']).stdout, end='')
            print(ui.command([executable, ui.ELF, profiles, 'profiles']).stdout, end='')
            print(ui.command([executable, ui.ELF, details, 'details']).stdout, end='')


if __name__ == '__main__':
    unittest.main()
