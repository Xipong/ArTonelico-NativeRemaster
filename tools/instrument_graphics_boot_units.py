"""Own retail graphics initialization and retire the last SDK DIRECT authors.

This runs after the immutable image/scene source migrations. The CPU keeps its
real allocator records, CRT and vblank integration; renderer state and frame
clears are native work, with no mutable display envelope or SDK context.
"""
from __future__ import annotations
from functools import lru_cache

import hashlib
import re
import struct

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
OWNER = 'unit_0001.cpp'
# Complete authored spans; all old continuation labels reject entry.
SPANS = {
    'unit_0000.cpp': (
        (0x10063c, 0x100940, None, '7825312fe026d12e0494ce1131a08d22909f09b0f169251d5ee8001497f23786'),
    ),
    'unit_0001.cpp': (
        (0x106360, 0x106388, 'allocation_entry', '4d718d72ee45a5226c7f77eac9b4cb5d5495896243980df338cefb85781dffbb'),
        (0x106388, 0x106570, 'initialize', 'bb9c06888f7b6da7643bec61eb9b776eba3df0da61babbaa7414e736c7ccfaee'),
        (0x106584, 0x106768, 'skip_envelope', 'e6a4013cb6cfc660761791bc46b04d025de92d7f9dad434c9bfd9f5073b139a8'),
        (0x1067a0, 0x1067d4, 'publish_first', '333faddb93053aac22af0ee62a25f99b1ba6f7dcda461d55ae3f63e10dc17ea7'),
        (0x1067e0, 0x106800, 'finish_initialization', '305c88dc489d828d4cdb5cbb11ac8338b7f492a72cfe8256874a4dd297ddde1d'),
        (0x106844, 0x1068b4, 'begin_frame', 'b83463264c2948454a22e847339b5c421fd87d4c92b0ed1ff7c6bfb565caf744'),
        (0x1068c0, 0x1068f4, 'frame_counter', '97a444dbf5946d7488313615e3c20b663dd66a5d6c35eceac15e18e0d7081f5c'),
        (0x1068fc, 0x106904, 'finish_frame', 'dedf9f373493b1c1a5b72981d86bd83c4938cfa27cef651eb32d50641cdf0d0a'),
    ),
    'unit_0003.cpp': (
        (0x10d21c, 0x10d25c, 'surface_descriptor', '2883f88ff492e5eb8e8f0b48eca87b3836d57743c9ac3cdc8bc790d5267e2c2b'),
        (0x10d350, 0x10d388, 'skip_transfer', 'c1ffb6292a80383430d3191f99f6cdca09eadfe622b8b9f351510fe08800c778'),
    ),
    'unit_0014.cpp': (
        (0x1509d0, 0x150a08, None, 'eb7ea6b0f93e7e5f4b3d9421c0f07cabeff40297235e40a5f81ec6a921cf550f'),
    ),
    'unit_008B.cpp': (
        (0x32eb28, 0x32ec00, None, 'e69883c0c3fa65e0ebf284a55f0ca893d423b16fff3e25944d61020d15f5add4'),
        (0x32f710, 0x32fae0, None, '0596b5a11857cde08059212d32aed5210cfee74148705a0266fcfc76ca0f56fb'),
    ),
    'unit_008C.cpp': (
        (0x330100, 0x330bc8, None, '3ad6d0adc7d19634776d778e0ec5fac8369337bc5699aaf1939b77342e6d6be5'),
        (0x330e78, 0x331200, None, '807f44cb16544a785e75657a4603df9dbc17fad3720bf41bfbf53dff4d7092ec'),
        (0x331300, 0x3313c8, None, '39df1a8dd3034f161e7f15855e27b42e9a15f13dd27b37ec0785310b15c240b1'),
    ),
    'unit_008D.cpp': (
        (0x3351a8, 0x3352c0, None, '3e8677e09e99b913684718b9ed23cf1dcf6457ca55590722c5435f6196a7c962'),
        (0x335520, 0x335628, None, '443ee036bc6d739e19758da05b7f1356a3fab4c27a5604f4eb4d4acfdc82466a'),
        (0x335628, 0x335758, None, '202f068947e4b905b298fc189436cdf94a5d456c9921801a4b2b268b7180cfce'),
        (0x335758, 0x335810, None, 'a06ef3f10ef38ec250ecd2eb6a3de76ed37387df3637432fcbf6e7dadc4345f7'),
        (0x335c00, 0x335c50, None, '4960276b7559e8c19233b64d47751bb8f144f08b7be15b58a682b4d897eae9a8'),
        (0x335c98, 0x335d08, None, '9b5c3ba078c6a1696e3a6209af950c662b97e862fb06a94ba1793bfaf1baecb0'),
        (0x335d08, 0x335e30, None, 'f0669c31b2043299b74501565b594af8ab6c1f0c373dc4ff2df8e544919d62b1'),
        (0x335e30, 0x335e78, None, '097e8f864f4ae61ce97075c03704884823de53aacf95d63168dd10edc4ea9808'),
    ),
    'unit_008F.cpp': (
        (0x33d2a8, 0x33d6e0, None, 'ca371b9f8c8ee5d46f56c4b91a543ab8b00585bd2fb791f73f8eb41a3966b6b0'),
        (0x33d9d0, 0x33dc68, None, '51b4f5a987a2bbef5868758f6564dbf465c36b1bef428e6ee88ad3988a82dea7'),
        (0x33ec78, 0x33ef60, None, 'b87bb149312f1e108c07f5ac95bffda63b78fd849a52639dde398ff3c489dd21'),
        (0x33f088, 0x33f170, None, 'bd00cfa48dabc49a5829ce7875614f29d647c8b010067b180421d50227b86d8f'),
        (0x33e200, 0x33e340, None, 'd37c24042f3d6cecbc3517ba7ab3820dc0ce423661d21d583b2e7fc54db55728'),
        (0x33e4c0, 0x33eb50, None, '569e319cf19cb8b39372d8e6806091def4719bd7427f44f6bfc42e81755d05a9'),
    ),
}
GUARDS = ((0x106320, 0x10694c), (0x3351a8, 0x335e78))
CALLERS = {
    0x33d2a8: (0x106598,0x1065d0,0x33da4c,0x33da68,0x33ecf4,0x33ed10),
    0x33d620: (0x3308e0,0x3308f0,0x33ef80),
    0x33d9d0: (0x330218,),
    0x33ec78: (0x106568,),
    0x33f088: (0x33ef90,0x33efa0),
    0x33e200: (0x10c1ec,0x10c2b0,0x1344f8),
    0x33e4c0: (0x10c20c,0x10c2d0,0x134530),
    0x330100: (0x330484,0x3304a4),
    0x330188: (0x330790,),
    0x330588: (0x1063ac,),
    0x330698: (0x1063dc,),
    0x330948: (0x106414,),
    0x3309e8: (0x10641c,),
    0x330a30: (0x106424,),
    0x330e78: (),
    0x331300: (),
    0x3351a8: (0x1064c4,),
    0x335520: (0x10648c,),
    0x335628: (0x106470,),
    0x335758: (0x10644c,),
    0x335c00: (0x106434,),
    0x335c98: (0x1064a4,),
    0x335d08: (0x1064e8,),
    0x335e30: (0x106494,),
}


def block(text, first, last):
    begin, end = f'L_{first:08X}:\n', f'L_{last:08X}:\n'
    if text.count(begin) != 1 or text.count(end) != 1 or text.index(begin) >= text.index(end):
        raise ValueError('native graphics boot boundaries changed')
    return text[text.index(begin):text.index(end)]


def validate_elf(elf):
    # All generated units share the same immutable ELF image in a build.
    _validate_image(bytes(elf))


@lru_cache(maxsize=1)
def _validate_image(elf):
    if len(elf) != 9974324 or hashlib.sha256(elf).hexdigest() != ELF_SHA256:
        raise ValueError('native graphics boot requires the pinned retail ELF')
    callers = {target: [] for target in CALLERS}
    pointers = {target | alias for target in CALLERS
                for alias in (0, 0x20000000, 0x30000000, 0x80000000, 0xa0000000)}
    for offset, (word,) in enumerate(struct.iter_unpack('<I', elf[:len(elf)//4*4])):
        if word in pointers:
            raise ValueError('retired graphics SDK acquired an indirect owner')
        target = (word & 0x3ffffff) * 4
        if word >> 26 in (2, 3) and target in callers:
            callers[target].append(offset*4+0xff000)
    if {target: tuple(sites) for target, sites in callers.items()} != CALLERS:
        raise ValueError('native graphics SDK caller census changed')


def prefix(elf):
    lines = ['#include "at1_graphics_boot_source.hpp"', 'namespace {']
    for index, (first, last) in enumerate(GUARDS):
        data = elf[first-0xff000:last-0xff000]
        lines += [f'constexpr std::uint8_t at1_graphics_boot_guard_{index}[]={{' +
                  ','.join(str(byte) for byte in data) + '};']
    lines += ['constexpr ps2::graphics_boot_source::Guard at1_graphics_boot_guards[]={']
    lines += [f'{{0x{first:x}u,at1_graphics_boot_guard_{index}}},'
              for index, (first, _) in enumerate(GUARDS)]
    lines += ['};', 'constexpr ps2::graphics_boot_source::Binding at1_graphics_boot_binding{at1_graphics_boot_guards};', '}']
    return '\n'.join(lines)+'\n'


def instrument_unit(name, text, elf):
    if name not in SPANS:
        return text
    validate_elf(elf)
    if 'graphics_boot_source::' in text:
        raise ValueError('native graphics boot already instrumented')
    for first, last, owner, expected in SPANS[name]:
        old = block(text, first, last)
        authored = old
        if owner == 'surface_descriptor':
            authored = authored.replace('    ps2::at1_display_source::bind_texture_descriptor(c);\n', '', 1)
        if hashlib.sha256(authored.encode()).hexdigest() != expected:
            raise ValueError(f'complete graphics SDK author changed: {first:#x}')
        labels = re.findall(r'^(L_[0-9A-F]{8}):$', old, re.M)
        replacement = labels[0]+':\n'
        if owner == 'allocation_entry':
            replacement += '    st32(c.r[18].w[0]+64u,0);\n    c.budget-=1;\n    goto L_00106388;\n'
        elif owner == 'initialize':
            replacement += '    ps2::graphics_boot_source::prepare(c,at1_graphics_boot_binding);\n    goto L_00106570;\n'
        elif owner == 'skip_envelope':
            replacement += '    ps2::graphics_boot_source::initialize(c,at1_graphics_boot_binding);\n    goto L_00106768;\n'
        elif owner == 'begin_frame':
            replacement += '    ps2::graphics_boot_source::begin_frame(c,at1_graphics_boot_binding);\n    goto L_001068B4;\n'
        elif owner == 'finish_initialization':
            replacement=old[:old.index('    c.budget -= 8;')]
            replacement+='    st32(c.r[18].w[0]+100u,0);\n    c.budget-=7;\n    goto L_00106800;\n'
        elif owner == 'frame_counter':
            call=next(line for line in old.splitlines(True) if '0x0010D1ECu' in line)
            replacement+='    set32(c.r[15],c.r[15].w[0]+1u);\n    st32(c.r[16].w[0]+32u,c.r[15].w[0]);\n'
            replacement+='    c.budget-=4;\n'+call+'    goto L_001068F4;\n'
        elif owner == 'finish_frame':
            replacement+='    goto L_00106904;\n'
        elif owner == 'surface_descriptor':
            call = old[old.index('    { c.r[31].sd[0] = static_cast<std::int32_t>(0x0010D25Cu);'):]
            replacement += '    ps2::at1_display_source::bind_texture_descriptor(c);\n'
            replacement += '    c.r[6].d[0]=0;\n    c.r[5].sd[0]=static_cast<std::int16_t>(ld16(c.r[17].w[0]+60));\n'
            replacement += '    c.r[4].d[0]=c.r[16].d[0];\n    set32(c.r[7],640);\n    c.budget-=((c.r[15].w[0]&1u)^(c.r[16].w[0]==3u)) ? 15:16;\n'
            replacement += call+'    goto L_0010D25C;\n'
        elif owner == 'skip_transfer':
            replacement += '    goto L_0010D388;\n'
        elif owner == 'publish_first':
            # Keep the existing native publisher and its original return PC.
            # Only the obsolete depth-mask cache preceding it disappears.
            call = old[old.index('    c.r[4].d[0] = c.r[19].d[0] + 0ull;'):]
            replacement += call.replace('c.budget -= 13;', 'c.budget -= 3;', 1)
            replacement += '    goto L_001067D4;\n'
        replacement += ''.join(label+':\n' for label in labels[1:])
        replacement += '    ps2::graphics_boot_source::retired_continuation();\n'
        text = text.replace(old, replacement, 1)
    return (prefix(elf) if name == OWNER else '#include "at1_graphics_boot_source.hpp"\n') + text
