"""Observe retail effect author calls in CPU differential tests."""
from aot_stage import ELF_SHA256, sha


def authenticate_elf(elf):
    if sha(elf) != ELF_SHA256:
        raise ValueError('unsupported effect-source ELF')


UNIT_PINS = {
    'unit_0004.cpp': '88c4a2c9c5039c7725bf50649ba7639db49c9f6626772140922e17bc11d84072',
    'unit_0009.cpp': '27536dc616467d7c54746e6e53f50536cfe4907deb475e1130d5952bdd0aaa6f',
    'unit_0016.cpp': 'be2efb9483b54a6b53640bf80f5b9c4c0dc67e7e0c002a0b35c7e1523a052325',
    'unit_001E.cpp': '21e0e9a4a19bd87f0f30261479fdb1c193af1b6357b6a2d37862f7ad517fb989',
    'unit_001F.cpp': '89a6d2f8e6ce6dc483becaa78dc17b6c01c55b1e80abda9a643b1fd416213a65',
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
