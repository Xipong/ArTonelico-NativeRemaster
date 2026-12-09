"""Observe retail effect author calls in CPU differential tests."""
from aot_stage import ELF_SHA256, sha


def authenticate_elf(elf):
    if sha(elf) != ELF_SHA256:
        raise ValueError('unsupported effect-source ELF')


UNIT_PINS = {
    'unit_0004.cpp': 'a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909',
    'unit_0009.cpp': '558487100037d16ad62720edff311d2019a7a3d303c5327199f9893178f27818',
    'unit_0016.cpp': '6eee63d10c1166845049a93a5105f2ebc3b9572163a8fded4add17bebfe8e9af',
    'unit_001E.cpp': '38fe9617c78a37a2b8d01430df91aa16a168a45a1ea3673e843369fc47ec0aef',
    'unit_001F.cpp': 'ade412d456fc004f9d3125e789b0044b462b54fe620712c63c3890ce82fb3003',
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
def transform_unit(name, source):
    if sha(source) != UNIT_PINS[name]:
        raise ValueError(f'effect-source AOT input drift: {name}')
    text = source.decode('ascii')
    for pc, call in AUTHOR_SITES.get(name, ()):
        anchor = f'\nL_{pc:08X}:\n'
        if text.count(anchor) != 1:
            raise ValueError(f'effect-source label drift: 0x{pc:x}')
        text = text.replace(anchor, f'{anchor}    ps2::at1_effect_author::{call};\n', 1)
    if name == 'unit_001E.cpp':
        for anchor in (PAINT, DIRECT_PAINT):
            if text.count(anchor) != 1:
                raise ValueError('effect-source paint call drift')
            text = text.replace(anchor, '    ps2::at1_effect_author::paint(c);\n' + anchor, 1)
    return ('#include "retail_author.hpp"\n' + text).encode('ascii')
