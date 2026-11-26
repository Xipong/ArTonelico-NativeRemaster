#!/usr/bin/env python3
"""Read-only retail effect-author feed and trace in a private AOT candidate.

Apply only to a fresh private generated tree. The trace is disabled unless the
child process receives AT1_EFFECT_SOURCE_TRACE=first:last (EE frames).
The independent typed feed is disabled unless the EE thread installs a sink.
These are observation hooks. 0x17f244/0x17f1a0 open capture, not replacement;
publication happens after the original author returns. A PLAYER cut needs a
preflight/commit boundary before the first original submission, ownership of
every clear/paint/repaint and every consumer of each generation (including
mode 17's standalone 0x1799b0 route), and preservation of ordered scene/depth
writes and surviving actor, allocator and render-state side effects. A refusal
must leave the whole original route intact. Verify both live routes with one
owner per pass and no double submission before enabling it.
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
from struct import unpack_from

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
UNIT_PINS = {
    'unit_0004.cpp': 'a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909',
    'unit_0009.cpp': '558487100037d16ad62720edff311d2019a7a3d303c5327199f9893178f27818',
    'unit_0016.cpp': '6eee63d10c1166845049a93a5105f2ebc3b9572163a8fded4add17bebfe8e9af',
    'unit_001E.cpp': '38fe9617c78a37a2b8d01430df91aa16a168a45a1ea3673e843369fc47ec0aef',
    'unit_001F.cpp': 'ade412d456fc004f9d3125e789b0044b462b54fe620712c63c3890ce82fb3003',
}
INCLUDE = '#include "at1_effect_source_trace.hpp"\n'
AUTHOR_INCLUDE = '#include "at1_effect_author.hpp"\n'
SITES = {
    'unit_0004.cpp': ((0x1119f0, 'vertex_pair(c, false)'),),
    'unit_0016.cpp': ((0x158038, 'vertex_pair(c, true)'),),
    'unit_001E.cpp': ((0x17abd8, 'wrapper(c)'), (0x17b1a4, 'wrapper_end(c)'),
                     (0x17bb2c, 'wave_begin(c, 0)'), (0x17bf44, 'wave_begin(c, 1)')),
    'unit_001F.cpp': ((0x17f0bc, 'dispatch_effect(c)'),),
}
PAINT = '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x0017AD90u);'
DIRECT_PAINT = '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x00179BC4u);'
AUTHOR_SITES = {
    'unit_0004.cpp': ((0x1119f0, 'sprite(c, false)'), (0x111f58, 'quad(c, false)')),
    'unit_0009.cpp': ((0x126328, 'hse_draw(c, false)'), (0x127abc, 'hse_draw(c, true)')),
    'unit_0016.cpp': ((0x158038, 'sprite(c, true)'), (0x158198, 'quad(c, true)')),
    'unit_001E.cpp': ((0x17abd8, 'author_begin(c, true)'), (0x1799b0, 'author_begin(c, false)'),
                     (0x17b1dc, 'clear_surface(c)'), (0x17ad90, 'paint_end(c)'),
                     (0x179bc4, 'paint_end(c)'), (0x17ae5c, 'scissor(c)'), (0x179c9c, 'scissor(c)'),
                     (0x17b1a4, 'author_end(c, 0x17b1a4)'), (0x179e6c, 'author_end(c, 0x179e6c)'),
                     (0x17b454, 'draw_begin(c, -1)'), (0x17b6c4, 'draw_end(c)'),
                     (0x17b724, 'quad_begin(c)'), (0x17bb10, 'quad_end(c)'),
                     (0x17bb2c, 'draw_begin(c, 0)'), (0x17bc88, 'wave_count(c, 0)'), (0x17bf00, 'draw_end(c)'),
                     (0x17bf44, 'draw_begin(c, 1)')),
    'unit_001F.cpp': ((0x17f1a0, 'branch_begin(c, 5)'), (0x17f1a8, 'branch_end(c, 0x17f1a8)'),
                     (0x17f15c, 'plain_begin(c)'), (0x17f190, 'branch_end(c, 0x17f190)'),
                     (0x17f1bc, 'plain_begin(c)'), (0x17f214, 'branch_end(c, 0x17f214)'),
                     (0x17f22c, 'plain_begin(c)'), (0x17f234, 'branch_end(c, 0x17f234)'),
                     (0x17f244, 'wave_begin(c)'), (0x17f24c, 'branch_end(c, 0x17f24c)'),
                     (0x17c0a0, 'wave_count(c, 1)'), (0x17c318, 'draw_end(c)'), (0x17c35c, 'unsupported(c)')),
}
ELF_WORDS = {
    0x17abd8: 0x27bdff80, 0x17ad88: 0x0c0498ca, 0x17ad90: 0x0c05ecd2,
    0x17b074: 0x0c05eecb, 0x17b0b8: 0x0c05efd1,
    0x17bb2c: 0x27bdff30, 0x17bf44: 0x27bdff30,
    0x17be54: 0x0c055ff2, 0x17bee8: 0x0c04467c, 0x17c26c: 0x0c055ff2,
    0x17c300: 0x0c04467c, 0x17f0bc: 0x27bdfff0,
    0x126328: 0x27bdff70, 0x127abc: 0x27bdfea0,
    0x111f58: 0x27bdffd0, 0x158198: 0x14400049, 0x17bb10: 0xdfb100a8,
    0x1799b0: 0x27bdff80, 0x179bbc: 0x0c0498ca, 0x179bc4: 0x0c05ecd2,
    0x179c9c: 0x92050083, 0x179e6c: 0xdfb10028,
    0x17ae5c: 0x1aa000a9, 0x17b1dc: 0x27bdffa0, 0x17b454: 0x27bdff90,
    0x17b6c4: 0x03e00008, 0x17b724: 0x4680a520, 0x17bc88: 0x46800020, 0x17bf00: 0xdfb00060,
    0x17c0a0: 0x46800020, 0x17c318: 0xdfb00060, 0x17c35c: 0x27bdff00,
    0x17f1a0: 0x0c05fa9f, 0x17f1a8: 0x10000031, 0x17f244: 0x0c05f97c, 0x17f24c: 0x10000008,
    0x17f15c: 0xde0f0100, 0x17f190: 0x8e0f0008, 0x17f1bc: 0xde0f0100,
    0x17f214: 0x10000016, 0x17f22c: 0x0c05f844, 0x17f234: 0x1000000e,
}


def authenticate_elf(elf):
    if sha256(elf).hexdigest() != ELF_SHA256:
        raise ValueError('unsupported effect-source ELF')
    phoff = unpack_from('<I', elf, 28)[0]
    if unpack_from('<6I', elf, phoff) != (1, 0x1000, 0x100000, 0x100000, 9938616, 12745834):
        raise ValueError('effect-source PT_LOAD mapping drift')
    for pc, expected in ELF_WORDS.items():
        if unpack_from('<I', elf, pc-0xff000)[0] != expected:
            raise ValueError(f'effect-source ELF instruction drift: 0x{pc:x}')


def transform_unit(name, source):
    if sha256(source).hexdigest() != UNIT_PINS[name]:
        raise ValueError(f'effect-source AOT input drift: {name}')
    text = source.decode('ascii')
    for namespace, sites in (('at1_effect_source_trace', SITES), ('at1_effect_author', AUTHOR_SITES)):
        for pc, call in sites.get(name, ()):
            anchor = f'\nL_{pc:08X}:\n'
            if text.count(anchor) != 1:
                raise ValueError(f'effect-source label drift: 0x{pc:x}')
            text = text.replace(anchor, f'{anchor}    ps2::{namespace}::{call};\n', 1)
    if name == 'unit_001E.cpp':
        for anchor in (PAINT, DIRECT_PAINT):
            if text.count(anchor) != 1:
                raise ValueError('effect-source paint call drift')
            hook='    ps2::at1_effect_author::paint(c);\n'
            if anchor==PAINT:
                hook+='    ps2::at1_effect_source_trace::paint(c);\n'
            text=text.replace(anchor,hook+anchor,1)
    return (AUTHOR_INCLUDE+INCLUDE+text).encode('ascii')


def prepare(source, output, elf):
    """Publish only changed units; the caller overlays them in its private build tree."""
    source, output = source.resolve(strict=True), output.resolve()
    if output.exists() or output.is_relative_to(source) or source.is_relative_to(output):
        raise ValueError('effect-source requires a fresh, non-overlapping output')
    authenticate_elf(elf.read_bytes())
    units = {name: transform_unit(name, (source/name).read_bytes()) for name in UNIT_PINS}
    output.mkdir()
    for name, data in units.items():
        (output/name).write_bytes(data)
    receipt = {'format': 'at1-effect-source-diagnostic-v1', 'elf_sha256': ELF_SHA256,
               'input': UNIT_PINS, 'output': {name: sha256(data).hexdigest() for name, data in units.items()}}
    (output/'effect-source-receipt.json').write_text(json.dumps(receipt, indent=2)+'\n')
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('input','output','elf'):
        parser.add_argument('--'+name, required=True, type=Path)
    args = parser.parse_args()
    print(json.dumps(prepare(args.input,args.output,args.elf)))


if __name__ == '__main__':
    main()
