"""Publish source font and untextured rectangles after semantic observers bind.

This is the final source retirement stage. Earlier transforms still authenticate
their original complete bodies; this stage authenticates their exact projections
and removes the obsolete graphics storage and queue continuations.
"""
from aot_stage import replace_once as exact, require_retail_elf, retired_labels
from hashlib import sha256

from instrument_effect_asset_units import body
from instrument_text_units import HYMMNOS_SPLIT

SOURCES = {
    'unit_0003.cpp': ((0x10f6a4, 0x10f7e0,
        '1ff59743740c2d88eaa6f80cec4b5239f78d3dc0374a05e7c7ccbe2ee42b2ea7'),),
    'unit_0006.cpp': ((0x119a94, 0x11a22c,
        'f052dd323efbd57fa4d9cf63b98d8b2318f4b3362714237a553c9eb9fd549a11'),),
    'unit_000C.cpp': (
        (0x131c2c, 0x131f14,
         'fa5beae22a1af128c661d451bd00e74c71e684cfea5f9cd6136b6109174195a1'),
        (0x13288c, 0x1329f4,
         '8ce29f69ee0eb655f15285f4612c6157023f2231b9a61c3001828d47f314ab07'),
    ),
}


def original(block):
    # These are observations of source geometry only. Their runtime calls
    # move into the native source author alongside the completed Draw.
    block=block.replace(HYMMNOS_SPLIT,'')
    for expression in (
        'party_number_xyz(c, c.r[14].d[0])',
        'party_number_xyz(c, c.r[17].d[0])',
        'text_xyz(c.r[14].d[0])',
        'party_bar_xyz(c, c.r[14].d[0])',
    ):
        block=block.replace(f'    (void)ps2::at1_widescreen::session().{expression};\n','')
    block=block.replace('    (void)ps2::at1_widescreen::session().observe_text_cache_miss(c);\n','')
    return block


def retired(old, keep):
    return retired_labels(old, keep, "throw std::runtime_error(\"Retired font graphics continuation\");", leading_newline=True)


def instrument_unit(name,text,elf):
    if name not in SOURCES:return text
    require_retail_elf(elf)
    for lo,hi,aot_pin in SOURCES[name]:
        if sha256(original(body(text,lo,hi)).encode('ascii')).hexdigest()!=aot_pin:
            raise ValueError(f'native font complete AOT drift: {lo:#x}')
    if name=='unit_0003.cpp':
        old=body(text,0x10f6a4,0x10f7e0)
        # Preserve the source frame so party/bar observers retain the exact
        # parent invocation and the original source record in s1.
        prefix=old[:old.index('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00950000u);')]
        tail=old[old.index('    c.r[16].d[0] = ld64((c.r[29].w[0] + 16u));'):]
        new=prefix+'    c.r[17].d[0] = c.r[5].d[0];\n'
        new+='    ps2::at1_font_source::bar(c);\n'+tail
        text=exact(text,old,new+retired(old,{0x10f6a4}))
    elif name=='unit_0006.cpp':
        old=body(text,0x11a000,0x11a1cc)
        new=('\nL_0011A000:\n'
             '    ps2::at1_font_source::numbers(c);\n'
             '    goto L_0011A1CC;\n')
        text=exact(text,old,new+retired(old,{0x11a000}))
        # The source batch is bounded by the 256 layout records. Its image
        # transition split survives, but a former packet-bank size does not.
        text=exact(text,
            '    c.r[14].d[0] = c.r[13].sd[0] < 255ll ? 1ull : 0ull;\n'
            '    set32(c.r[15], 0u + 254u);\n'
            '    c.r[21].d[0] = c.r[13].d[0] + 0ull;\n'
            '    if (c.r[14].d[0] == 0) c.r[21].d[0] = c.r[15].d[0];\n',
            '    c.r[21].d[0] = c.r[13].d[0];\n')
    else:
        old=body(text,0x131c2c,0x131ef0)
        guard='    { const bool t = c.r[15].d[0] == 0ull; c.r[2].d[0] = 0ull + 0ull;  if (t) { goto L_00131EF8; } }\n'
        prefix=old[:old.index(guard)+len(guard)]
        new=prefix+'    ps2::at1_font_source::glyphs(c);\n    goto L_00131EF0;\n'
        text=exact(text,old,new+retired(old,{0x131c2c}))
        old=body(text,0x132954,0x1329f4)
        tail=old[old.index('    c.r[16].d[0] = ld64((c.r[29].w[0] + 16u));'):]
        new=('\nL_00132954:\n'
             '    st32((c.r[29].w[0] + 12u), c.r[14].w[0]);\n'
             '    ps2::at1_font_source::rectangle(c);\n'+tail)
        text=exact(text,old,new+retired(old,{0x132954}))
    return '#include "at1_font_source.hpp"\n'+text
