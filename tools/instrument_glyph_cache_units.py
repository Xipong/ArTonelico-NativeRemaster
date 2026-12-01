"""Retire the glyph-cache SDK uploads and bind both authored consumers."""
from hashlib import sha256
import re

from instrument_effect_asset_units import body
from resource_profile import load_profile, validate_elf

UNITS={'unit_0004.cpp','unit_000B.cpp','unit_000C.cpp'}
SOURCES=(
    (0x131708,0x131a8c,'dbb7b9c81cce3ea7f296cd56fa5600fe1a1fe3f372cf9eda0b62c40e2140dee3'),
    (0x131c2c,0x131f14,'ccc0b207028494184c80d29c90a004c1743480456ad6afe18a150fa1bb24c462'),
    (0x12cd90,0x12d158,'b72195c2523e706744d4bbe958ca550c2232d97d8a33077859878d1ea157daad'),
)
AOT=(
    (0x131708,0x131a8c,'a71b3cc073548a7cda6f5ca5d91d351a9a7dd7ef9185bc345dfc53d1a810d35a'),
    (0x131c2c,0x131f14,'fa5beae22a1af128c661d451bd00e74c71e684cfea5f9cd6136b6109174195a1'),
    (0x12cd90,0x12d158,'e723601d638bc776e8e955f218a8637f1822e1645a47675419df5849c476d10c'),
)


def authenticate_elf(elf):
    image=validate_elf(elf,load_profile())
    for lo,hi,pin in SOURCES:
        if sha256(image.read(lo,hi-lo)).hexdigest()!=pin:
            raise ValueError(f'glyph source ELF drift: {lo:#x}')
    if image.read(0xa76eb0,16).hex()!='0180000000403ed0264112244112f4ff':
        raise ValueError('glyph record tag table drift')
    return image


def exact(text,old,new):
    if text.count(old)!=1:
        raise ValueError('glyph source seam drift: '+old[:100])
    return text.replace(old,new,1)


def original(block):
    # Compose only the two existing, authenticated coordinate observations and
    # pointer notifications; keep their execution in the transformed writer.
    for lane in (72,88):
        store=f'    st64((c.r[12].w[0] + {lane}u), c.r[14].d[0]);\n'
        block=block.replace(store+'    (void)ps2::at1_widescreen::session().text_xyz(c.r[14].d[0]);\n',store)
    for pc,seam in ((0x12d08c,'colored_primitive'),(0x12d134,'primitive_drawn')):
        label=f'\nL_{pc:08X}:\n'
        block=block.replace(label+f'    ps2::at1_battle_pointer::notify(c, ps2::at1_battle_pointer::Seam::{seam});\n',label)
    return block


def retired(old,keep):
    labels=re.findall(r'^L_([0-9A-F]{8}):$',old,re.M)
    gone=[label for label in labels if int(label,16) not in keep]
    return (''.join(f'\nL_{label}:\n' for label in gone)+
        '    throw std::runtime_error("Retired glyph-cache graphics continuation");\n') if gone else ''


def instrument_unit(name,text,elf):
    if name not in UNITS:return text
    image=authenticate_elf(elf)
    if name=='unit_0004.cpp':
        lo,hi=0x111844,0x1119f0
        block=body(text,lo,hi)
        if sha256(image.read(lo,hi-lo)).hexdigest()!='cea3991f32cf44bc20b8b3aaa05ea6fdec2d01ad1bf0d391f390d6ac247826bc' or image.read(0x94b530,16).hex()!='018000000040ab60615353ffffffffff':
            raise ValueError('record sprite source ELF drift')
        if sha256(block.encode('ascii')).hexdigest()!='bd14770a7aeaff84cd2c93af7a68a7ac2945213b2ff7cdc60bfbb1d2dc4c5e4f':
            raise ValueError('record sprite complete source AOT body drift')
        store='    st64((c.r[13].w[0] + 16u), c.r[15].d[0]);\n'
        changed=exact(block,store,store+'    ps2::at1_ui_texture_source::stage_record_sprite(c);\n')
        changed=exact(changed,'L_00111880:\n','L_00111880:\n'
            '    if (ps2::at1_ui_texture_source::prepare_record_sprite(c)) goto L_00111900;\n')
        return '#include "at1_ui_texture_source.hpp"\n'+exact(text,block,changed)
    for lo,hi,pin in (AOT[:2] if name=='unit_000C.cpp' else AOT[2:]):
        if sha256(original(body(text,lo,hi)).encode('ascii')).hexdigest()!=pin:
            raise ValueError(f'glyph complete source AOT body drift: {lo:#x}')
    if name=='unit_000C.cpp':
        old=body(text,0x131778,0x1317d0)
        new=('\nL_00131778:\n'
            '    st32((c.r[16].w[0] + 4u), c.r[2].w[0]);\n'
            '    st16((c.r[16].w[0] + 10u), static_cast<std::uint16_t>(0u));\n'
            '    c.budget -= 2;\n'
            '    ps2::at1_glyph_cache::construct(c, true);\n'
            '    goto L_001317D0;\n')
        text=exact(text,old,new+retired(old,{0x131778}))
        old=body(text,0x1318c0,0x131978)
        prefix,tail=old.split('    set32(c.r[16], c.r[17].w[0] + 112u);\n')
        new=(prefix+'    c.budget -= 22;\n'
            '    ps2::at1_glyph_cache::construct(c, false);\n'
            '    st32((c.r[17].w[0] + 96u), c.r[18].w[0]);\n'
            '    goto L_00131978;\n'+retired(tail,set()))
        text=exact(text,old,new)
        for lo,hi,flush,resume,done,palette in (
            (0x131990,0x131a0c,0x1319b0,0x1319b8,0x1319f8,False),
            (0x131a0c,0x131a8c,0x131a38,0x131a40,0x131a74,True),
        ):
            block=body(text,lo,hi)
            texflush=('    c.budget -= 2;\n'
                f'    {{ c.r[31].sd[0] = static_cast<std::int32_t>(0x{flush:08X}u);  '
                'if (depth < kMaxDepth) unit_0003(c, 199u, depth + 1u); '
                'else { c.pc = 0x0010DE48u; return; } '
                f'if (c.pc != 0x{flush:08X}u) [[unlikely]] return; }}\n')
            changed=exact(block,texflush,'')
            tail=body(changed,resume,done)
            replacement=(f'\nL_{resume:08X}:\n'
                f'    ps2::at1_glyph_cache::refresh(c, {str(palette).lower()});\n'
                f'    goto L_{done:08X};\n'+retired(tail,{resume}))
            text=exact(text,block,exact(changed,tail,replacement))
        store='    st64((c.r[8].w[0] + 24u), c.r[15].d[0]);\n'
        block=body(text,0x131c2c,0x131f14)
        text=exact(text,block,exact(block,store,store+
            '    ps2::at1_glyph_cache::stage_text(c.r[8].w[0], c.r[15].d[0]);\n'))
    else:
        store='    st64((c.r[13].w[0] + 16u), c.r[15].d[0]);\n'
        block=body(text,0x12cd90,0x12d158)
        text=exact(text,block,exact(block,store,store+
            '    ps2::at1_glyph_cache::stage_record(c.r[13].w[0], c.r[19].w[0], c.r[15].d[0]);\n'))
    return '#include "at1_glyph_packets.hpp"\n'+text
