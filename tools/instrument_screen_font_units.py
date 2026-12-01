"""Publish source font and untextured rectangles after semantic observers bind.

This is the final source retirement stage. Earlier transforms still authenticate
their original complete bodies; this stage authenticates their exact projections
and removes the obsolete graphics storage and queue continuations.
"""
from hashlib import sha256
import re

from instrument_effect_asset_units import body
from instrument_text_units import HYMMNOS_SPLIT
from resource_profile import load_profile, validate_elf

SOURCES = {
    'unit_0003.cpp': ((0x10f6a4, 0x10f7e0,
        '6413ef4e3b428e35b9df3ee2bc8de7c4727aa56c7be3e0952d1be08b69abae77',
        '1ff59743740c2d88eaa6f80cec4b5239f78d3dc0374a05e7c7ccbe2ee42b2ea7'),),
    'unit_0006.cpp': ((0x119a94, 0x11a22c,
        '0d6925deb4b8e04cd61d93945875657ec8ecbeec8f06b19e6a6820ffb0acdfef',
        'f052dd323efbd57fa4d9cf63b98d8b2318f4b3362714237a553c9eb9fd549a11'),),
    'unit_000C.cpp': (
        (0x131c2c, 0x131f14,
         'ccc0b207028494184c80d29c90a004c1743480456ad6afe18a150fa1bb24c462',
         'fa5beae22a1af128c661d451bd00e74c71e684cfea5f9cd6136b6109174195a1'),
        (0x13288c, 0x1329f4,
         '3fd08b7136449d81fb5c24b28fede38785c349a5c45cfb17ed75d89a016ce5c2',
         '8ce29f69ee0eb655f15285f4612c6157023f2231b9a61c3001828d47f314ab07'),
    ),
}
UNITS=set(SOURCES)


def exact(text, old, new):
    if text.count(old)!=1:
        raise ValueError('native font seam drift: '+old[:100])
    return text.replace(old,new,1)


def original(block):
    # These are observations of source geometry only. Their runtime calls
    # move into the native source author alongside the completed Draw.
    block=block.replace(HYMMNOS_SPLIT,'')
    for register,offset,expression in (
        (19,72,'party_number_xyz(c, c.r[14].d[0])'),
        (19,88,'party_number_xyz(c, c.r[17].d[0])'),
        (12,72,'text_xyz(c.r[14].d[0])'),
        (12,88,'text_xyz(c.r[14].d[0])'),
        (13,8,'party_bar_xyz(c, c.r[14].d[0])'),
    ):
        block=block.replace(f'    (void)ps2::at1_widescreen::session().{expression};\n','')
        value='c.r[17].d[0]' if offset==88 and register==19 else 'c.r[14].d[0]'
        name='number' if register==19 else 'bar'
        block=block.replace(f'    ps2::at1_widescreen::session().hud_{name}_store(c, '
                            f'(c.r[{register}].w[0] + {offset}u), {value});\n','')
    block=block.replace('    ps2::at1_battle_hud::record_party_bar(c);\n','')
    block=block.replace('    (void)ps2::at1_widescreen::session().observe_text_cache_miss(c);\n','')
    block=block.replace('    ps2::at1_glyph_cache::stage_text(c.r[8].w[0], c.r[15].d[0]);\n','')
    return block


def retired(old, keep):
    labels=[int(label,16) for label in re.findall(r'^L_([0-9A-F]{8}):$',old,re.M)]
    labels=[label for label in labels if label not in keep]
    return (''.join(f'\nL_{label:08X}:\n' for label in labels)+
        '    throw std::runtime_error("Retired font graphics continuation");\n') if labels else ''


def authenticate(name,text,elf):
    image=validate_elf(elf,load_profile())
    if name=='unit_0006.cpp':
        for lo,hi,pin in (
            (0x3d25e8,0x3d2680,'c5d678c35326a0b2a0787aab9c92197f04bff0018b7074a1d46c998f950d8aba'),
            (0x3d4950,0x3d49a8,'ca8752f9af4e17a85c3e43592250e462b62d42c53917f26cbdd18d11e9ad17d9'),
        ):
            if sha256(image.read(lo,hi-lo)).hexdigest()!=pin:
                raise ValueError(f'native number conversion ELF drift: {lo:#x}')
    for lo,hi,elf_pin,aot_pin in SOURCES[name]:
        if sha256(image.read(lo,hi-lo)).hexdigest()!=elf_pin:
            raise ValueError(f'native font complete ELF drift: {lo:#x}')
        if sha256(original(body(text,lo,hi)).encode('ascii')).hexdigest()!=aot_pin:
            raise ValueError(f'native font complete AOT drift: {lo:#x}')
    return image


def instrument_unit(name,text,elf):
    if name not in UNITS:return text
    authenticate(name,text,elf)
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
