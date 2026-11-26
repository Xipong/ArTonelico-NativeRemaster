"""Source-bound AOT adapter for native authored effects, before GIF emission.

Authenticates the supported retail asset constructors and the exact dispatch
and writer scopes. It does not look at frame numbers, draw lists or GS output.
The runtime staging receipt decides whether the bounded original scope may
retire its raster kicks. This transition is not a full legacy-renderer removal.
"""
from __future__ import annotations

import argparse
from hashlib import sha256
import json
from pathlib import Path
import shutil
from struct import unpack

from instrument_effect_asset_units import SITES, authenticate_elf, body, instrument_unit
from instrument_hse_dma_units import shadow_flush

SCOPES = {
    'unit_0001.cpp': (), # terminal ordinary HSE writer DMA (see shadow_flush)
    'unit_001F.cpp': (
        (0x17f244,0x17f24c,'dab810980ad223bdc886d125042cbe44f0d3c0e233819f05341e9820b91abba4'),
        (0x17f1a0,0x17f1a8,'0730db8a7c495e1765d5d21cde94788fa087eb2d83ba13352a6a5baf29985bf4'),
        (0x17f15c,0x17f1a0,'b195c9d54b9c7130b298aef3ee133919f01c985ec9fe5955b41f0fa2bf1a2067'),
        (0x17f1bc,0x17f21c,'dfea571d966c57625fcdbf49bb54f3f47006208f6d2e049d305425b52b0915f2'),
        (0x17f22c,0x17f23c,'e21d6e1fe24585b45bb7e1bcdde7a1aa0fea2da4732d874f22e219e87f17f9c8'),
        (0x17f254,0x17f264,'34a1c6e5d8918bf01bdc1e56623f4388f6c99c90ed8ac386356860413e381ac2'),
        (0x17f264,0x17f270,'223b45505e4ffcf681bba5c0a4c9dc949ed6c3fee9193dbcf825f62708e4ef42'),
    ),
    'unit_0016.cpp': (
        (0x15806c,0x158080,'ad1af958e34aab161e15a493c867d98a4b2c870b347878cf9ecf8fb0d8a4eb50'),
        (0x15873c,0x15884c,'72e9588c40fd86a0d32ddf895abea2d9e7295eaa2eec2287085a80f7b4d3345b'),
    ),
    'unit_0018.cpp': ((0x1626e8,0x162748,'0f0a5b0895643c0e60f311c3dcfe0056d992413825d854c11306b8cebf87f35b'),),
    'unit_0009.cpp': (
        (0x126790,0x126abc,'bda0236474674d590f7e5a086b15211ced4061f95f57ca16814bdfd981027c6d'),
        (0x126abc,0x126edc,'c8b5dfe7acbcf1b760121d96b63689610124c230b7db771de338d0dff973aad4'),
        (0x127f08,0x127fc8,'12828b748070f657e24d5084f0ba225a6afb77fd95fd5baa07cdeca474f3d1c2'),
    ),
    'unit_000A.cpp': (
        (0x128210,0x1282c0,'e2c94e726bfcb21ed54b111e884a98d6e334501299e47608719d9cb678682f4c'),
        (0x1285c0,0x128670,'f0169c6cd915babcd8c139e6a3749c43d0c2f76210e03907e42744a8779312ac'),
    ),
    'unit_0004.cpp': (
        (0x111928,0x1119f0,'b1c2c78abca1eb3813ead65bfe4730c5c9144606462da2ead367cb8045392ad0'),
        (0x111a4c,0x111ac0,'b09f8a6b7ba70e5e839fc00ff4d9e01634248035e4945844f58a2af75a5fdae3'),
    ),
    'unit_0081.cpp': ((0x3068b4,0x306948,'014e53d188b60640c7d9af6a479eaf711870b778aa4da546764ddef17477686f'),),
    'unit_008F.cpp': ((0x33d8c8,0x33d9d0,'a18bb331d419920c6225b129d1485284c00f1de18aba46e5c51c0587c317cac5'),),
}
MODE5_ABI = {
    'unit_001F.cpp': ((0x17ea7c,0x17f050,'ea87191a395b7ecdc1a7844acc4c24e862e5c7fb9c4eabc14c0b7a428204c1d4'),),
    'unit_001E.cpp': (
        (0x17abd8,0x17b1dc,'872fadc01dd872a0bee63357f08afc5bc64db8b368b5e6c0731728d6ab6e9c08'),
        (0x17bb2c,0x17bf44,'adb10bfa06c416c275ac36f921dcabda688d61b004ec031f5bfeefcbc5026780'),
        (0x17b454,0x17b6cc,'c404328d012dcf3a5b4bdb2be4b3837a4890140b13954498a82f288441e2f1c7'),
    ),
}
# These read-only author bodies determine the plain/layered call ABI and
# every source-side write retained after native admission. A matching call
# site alone cannot authorize retirement after a changed helper.
PLAIN_ABI = {
    'unit_001F.cpp': ((0x17e110,0x17e5f0,'d234c8947863c8a61dc67881adaf7323e6d5de849857892311806237e35b36fa'),),
    'unit_001E.cpp': ((0x1799b0,0x179ea0,'3b7299689779685dbb4f5c4faa74ff783a94a7ccdb19c418844c948878ca7185'),),
}
# Bind the radial owner, its retained state/lifetime helpers, the scrolling
# overlay owner, every consumer, and their common typed render-state setters.
# These pins are checked before any edit, including units with no new store.
SPECIAL_ABI = {
    'unit_0001.cpp': ((0x106320,0x106570,'09acd49bb0149d182dec82fb6bf1977f9455dca2945a4f4d35708dac80785ae7'),),
    'unit_0003.cpp': (
        (0x10ddf0,0x10de48,'9153adf52f35031bea4b39ec8ee1368b651d063c4a2019b21df7777c9bd6edba'),
        (0x10df5c,0x10e02c,'71908b24a5f2c6fb539d81ffa0f9e1d3a8685e88fc1cf3692cea2587dd8569b0'),
        (0x10e490,0x10e5ec,'81910cce4b85cba6dea72cb63a634038fde5f3ea1c79a4ff84b799558c83731e'),
        (0x10e5ec,0x10eb08,'7049305b770aa34f9c74b3650d3adfb5bdd765118cce5ab7ef9d56a297c52bd1'),
        (0x10ecbc,0x10ed3c,'a5655ae93edf9d6348925cb16a6a87c6f2ead5dd81ed8571e6c6582fa24e3d07'),
    ),
    'unit_0004.cpp': (
        (0x111844,0x1119f0,'bd14770a7aeaff84cd2c93af7a68a7ac2945213b2ff7cdc60bfbb1d2dc4c5e4f'),
        (0x1119f0,0x111b00,'a403d7ddda0497268280a9065cc1763724f8e69aad9da5486083fb13d04fee77'),
    ),
    'unit_001E.cpp': (
        (0x179ea0,0x17a418,'94492f1ada8a5b488e7091ddbb8cb2f52f278fd4c2510bea43f02d43cf81970f'),
        (0x17a990,0x17abd8,'e49fabcb0bff5f121d81dc44f33629a9fd4453fb1d63d2411ede1996ca680df5'),
        (0x17b1dc,0x17b6cc,'45d70130d2da5deca5d343f6a614c3f85bb7f0c1c7fea10aea3ad9ec7908b0c2'),
    ),
    'unit_001F.cpp': (
        (0x17f050,0x17f084,'d93768ec4d57a965324aed429cdc22634f7d6de0423b8be528f108641b30aabd'),
        (0x17f084,0x17f0bc,'5659ffd9d27fd9e2ac9d65c4cbca45d3019b0cba48c2f6f61676ebe8c17fee7c'),
    ),
    'unit_0020.cpp': ((0x182e10,0x183100,'d77fef8a94220e9446422205dfdde267bb7185f5bd0742873953be83650c2109'),),
    'unit_0081.cpp': ((0x3061c8,0x306f94,'a4834f1fae54b63b67e87184e0dddc3ac43b1c7c77b35ae982a4d86707b31d12'),),
    'unit_008F.cpp': (
        (0x33d6e0,0x33d9d0,'1f0e508899585e4bb081874320a942e0ffb1f5d06b8686e55a399060bf4a7694'),
        (0x33ec78,0x33ef60,'2b5b38d0be911e18a2942d33d4f11539eb796c809d64e62430bfdfc62e0b27db'),
    ),
}
SOURCE_HELPERS = {
    'unit_0090.cpp': ((0x341f68,0x341f90,'e9ce926a9773f0e8b1129de8af006178aacf51d2309ab6f4b04881bea620a395'),),
    'unit_00B2.cpp': ((0x3cae98,0x3cb018,'dcbacf097e97fb52f2211cbcd77d1ffaf64bb8d24fb1cff0ca69c394f7710914'),),
    'unit_00B3.cpp': (
        (0x3cdec0,0x3ce258,'53e469ff7d547146901c5ec12757b04c88f71a015aad0d8b3af454ed0ed15d03'),
        (0x3cf198,0x3cf2e8,'04a4c781a4ff9aba349f1a422048bcd23abd71ad8c9a86f0399c06310d0fb25b'),
        (0x3cfb08,0x3cfc00,'d2e97228b26c993a681e1d71769d418114ad0d39f9b4ac63bc84c8cc1753e28e'),
    ),
}
PARTICLE_ABI = (
    (0x1622bc,0x162878,'37f4c9f9d6aed9be71fbb271a0693ab5728c7706a3364f5682e15b49e92f0f22'),
    (0x1635e4,0x16369c,'792cbb0c937205ce6f9401b3dedfe9e74e6b9e42f3ac94bf1dc348aa74cdb011'),
)
PARTICLE_ELF_WORDS = {
    0x12f948:0x0c0588af, 0x163650:0x0c0588af,
    0x1625fc:0x0c043655, 0x162674:0x0c041a53,
    0x1626bc:0xddcf0020, 0x1626c0:0xfdaf0010, 0x1626e8:0x46000146,
}
# The Windows translator emits these HSE lifecycle hooks before this
# transform. Preserve the predecessor; do not strip arbitrary instrumentation.
HSE_COMPOSED = {
    0x126790: '2f192a9a56ab466f3beca2d4f02277c6a81d751d534403d5a80329de51ec841a',
    0x126abc: '112c178ca726ef287ae98e5e9c91c0b96377d8b9010947dbc081ba49a881e494',
}
OWNER = '#include "at1_effect_graph_cut.hpp"\n'
INGRESS = '#include "at1_authored_effect_ingress.hpp"\n'
PARTICLE_INGRESS = '#include "at1_battle_particle_ingress.hpp"\n'
RESULT = 'at1-authored-effect-instrumentation.json'
FORMAT = 'at1-authored-effect-source-v1'
PRODUCTION = 'effect-families'
QUALIFICATION = 'qualification'
# Shadow and battle particles have independent (unqualified) consumers.
EFFECT_UNITS = {'unit_001F.cpp', 'unit_0016.cpp', 'unit_0009.cpp', 'unit_000A.cpp',
                'unit_0004.cpp', 'unit_0081.cpp', 'unit_008F.cpp'}
MODE5_READ_ONLY = 'unit_001E.cpp'
READ_ONLY = {MODE5_READ_ONLY,'unit_0001.cpp','unit_0003.cpp','unit_0020.cpp'} | set(SOURCE_HELPERS)


def units_for(profile):
    if profile == PRODUCTION:
        return set(SITES) | EFFECT_UNITS
    if profile == QUALIFICATION:
        return set(SITES) | set(SCOPES)
    raise ValueError('unknown authored effect slice: '+str(profile))


def digest(data):
    return sha256(data).hexdigest()


def exact(block, old, new):
    if block.count(old) != 1:
        raise ValueError('authored effect AOT writer drift: '+old.strip())
    return block.replace(old,new,1)


def known_optional(text, old, new=''):
    if text.count(old)>1:
        raise ValueError('HSE Shadow AOT body drift: duplicate predecessor edit')
    return text.replace(old,new,1)


def original_hse(block):
    # Only invert source instrumentation with a known producer/site. The
    # complete raw leaf and individual graph blocks are still authenticated.
    for pc,call in ((0x126790,'append_begin'),(0x126abc,'reject_rotated'),(0x126ea0,'append_complete')):
        label=f'\nL_{pc:08X}:\n'
        block=known_optional(block,label+f'    ps2::at1_hse_dma_hooks::{call}(c);\n',label)
    for offset, reg in ((64,14),(96,15)):
        line=f'    st32((c.r[12].w[0] + {offset}u), '
        value=f'c.r[{reg}].w[0]'
        block=known_optional(block,line+f'ps2::at1_widescreen::session().field_marker_x(c, {value}));\n',line+value+');\n')
    return block


def original_projected_hse(block):
    # Invert only the established read-only observations at their exact
    # source labels. Keep them in the emitted code and reject duplicates,
    # moved hooks, changed arguments or any other predecessor edits.
    hooks=(
        (0x127f08,'ps2::at1_scene_capture::sprite_begin(c);'),
        (0x12820c,'ps2::at1_battle_pointer::notify(c, ps2::at1_battle_pointer::Seam::hse_reserve_a);'),
        (0x1285c0,'ps2::at1_battle_pointer::notify(c, ps2::at1_battle_pointer::Seam::hse_reserve_b);'),
        (0x128728,'ps2::at1_scene_capture::sprite_end(c);'),
        (0x128728,'ps2::at1_battle_pointer::notify(c, ps2::at1_battle_pointer::Seam::body_drawn);'),
    )
    for pc,hook in hooks:
        label=f'\nL_{pc:08X}:\n'
        block=known_optional(block,label+'    '+hook+'\n',label)
    for pc in (0x127e40,0x128144,0x1284f8):
        label=f'\nL_{pc:08X}:\n'
        if label not in block:
            continue
        if block.count(label)!=1:
            raise ValueError('authored projected-HSE AOT body drift: duplicate source label')
        prefix,_,tail=block.partition(label)
        site,next_label,rest=tail.partition('\nL_')
        # A known PC argument at another branch is still changed source.
        # Normalize only this label's basic block, leaving misplaced calls
        # visible to the full-author SHA check below.
        site=known_optional(site,
            f'const bool t = c.r[2].d[0] != 0ull && !ps2::at1_widescreen::session().native_sprite_visible(c, 0x{pc:08X}u);',
            'const bool t = c.r[2].d[0] != 0ull;')
        block=prefix+label+site+next_label+rest
    return block


def authenticate_projected_hse(name, text):
    # The author crosses an AOT unit boundary. Bind the whole helper, not
    # merely the three tag stores. Known source observations and the
    # widescreen predicate preserve their hooks; original bytes still bind.
    if name == 'unit_0009.cpp':
        block=text[text.index('\nL_00127A0C:\n'):text.rindex('\n}\n\n}')+1]
        pin='3e89529a6d388cf86162deaeefe6efc73be56bb243bf3346a647b7ed6c8da60a'
    elif name == 'unit_000A.cpp':
        block=body(text,0x128000,0x1287d8)
        pin='a54d330419b98c1e575f7972a0767b1c034830ac739de44e8d860c640ab1501a'
        if digest(body(text,0x128f2c,0x12903c).encode('ascii'))!='abf751b04bfc9b8b3d1da51f0be1152c5d532352430bbe0d6adc8337d4743dc4':
            raise ValueError('authored projected-HSE AOT body drift: projector')
    else:
        return
    if digest(original_projected_hse(block).encode('ascii'))!=pin:
        raise ValueError('authored projected-HSE AOT body drift: '+name)


def graph_unit(name, text, profile=PRODUCTION):
    if name in SOURCE_HELPERS:
        for lo,hi,pin in SOURCE_HELPERS[name]:
            if digest(body(text,lo,hi).encode('ascii'))!=pin:
                raise ValueError(f'authored projected-HSE helper AOT body drift at {lo:#x}')
        return text
    authenticate_projected_hse(name,text)
    for lo,hi,pin in MODE5_ABI.get(name,()):
        if digest(body(text,lo,hi).encode('ascii'))!=pin:
            raise ValueError(f'authored mode-5 AOT body drift at {lo:#x}')
    for lo,hi,pin in PLAIN_ABI.get(name,()):
        if digest(body(text,lo,hi).encode('ascii'))!=pin:
            raise ValueError(f'authored plain-effect AOT body drift at {lo:#x}')
    for lo,hi,pin in SPECIAL_ABI.get(name,()):
        if digest(body(text,lo,hi).encode('ascii'))!=pin:
            raise ValueError(f'authored external/offset AOT body drift at {lo:#x}')
    if name not in SCOPES:
        return text
    if name=='unit_0001.cpp':
        return shadow_flush(text)
    if name=='unit_0018.cpp':
        for lo,hi,pin in PARTICLE_ABI:
            if digest(body(text,lo,hi).encode('ascii'))!=pin:
                raise ValueError(f'authored particle AOT body drift at {lo:#x}')
    if name=='unit_0009.cpp':
        leaf=body(text,0x126328,0x126f18)
        if digest(original_hse(leaf).encode('ascii'))!='d4ccdd19ea85c170b190f0d2a28f918fce48bac791ea268303dd719cb7f24122':
            raise ValueError('HSE Shadow AOT body drift: writer')
    for lo, hi, pin in SCOPES[name]:
        block = body(text,lo,hi)
        verified = {pin}
        if name=='unit_0009.cpp' and lo in HSE_COMPOSED:
            verified.add(HSE_COMPOSED[lo])
        original=original_hse(block) if name=='unit_0009.cpp' else block
        if name in ('unit_0009.cpp','unit_000A.cpp'):
            original=original_projected_hse(original)
        if digest(block.encode('ascii')) not in verified and not (
                digest(original.encode('ascii'))==pin):
            raise ValueError(f'authored effect AOT body drift: {name}:{lo:08x}')
        if lo == 0x17f244:
            changed = exact(block,'if (depth < kMaxDepth) unit_001F(c, 160u, depth + 1u);',
                'if (depth < kMaxDepth) { ps2::at1_effect_graph_cut::Scoped effect_cut(c, '
                'ps2::at1_authored_effect_ingress::stage_wave(c), true); unit_001F(c, 160u, depth + 1u); '
                'if (c.pc == 0x0017F24Cu) ps2::at1_effect_graph_cut::finish(c); }')
        elif lo == 0x17f1a0:
            changed = exact(block,'if (depth < kMaxDepth) unit_001F(c, 169u, depth + 1u);',
                'if (depth < kMaxDepth) { ps2::at1_effect_graph_cut::Scoped effect_cut(c, '
                'ps2::at1_authored_effect_ingress::stage_mode5(c), true, ps2::at1_effect_graph_cut::Author::mode5); '
                'unit_001F(c, 169u, depth + 1u); '
                'if (c.pc == 0x0017F1A8u) ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::mode5); }')
        elif lo in (0x17f15c,0x17f1bc,0x17f22c):
            layered=lo==0x17f22c
            author='layered' if layered else 'plain'
            unit,slot=('001F',150) if layered else ('001E',210)
            return_pc=0x17f234 if layered else 0x17f190 if lo==0x17f15c else 0x17f214
            changed=exact(block,f'if (depth < kMaxDepth) unit_{unit}(c, {slot}u, depth + 1u);',
                'if (depth < kMaxDepth) { ps2::at1_effect_graph_cut::Scoped effect_cut(c, '
                f'ps2::at1_authored_effect_ingress::stage_{author}(c), true, ps2::at1_effect_graph_cut::Author::{author}); '
                f'unit_{unit}(c, {slot}u, depth + 1u); '
                f'if (c.pc == 0x{return_pc:08X}u) ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::{author}); }}')
            # Both recursive execution and return through the central AOT
            # dispatcher reach the same authenticated completion boundary.
            anchor=f'\nL_{return_pc:08X}:\n'
            changed=exact(changed,anchor,anchor+
                f'    ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::{author});\n')
        elif lo in (0x17f254,0x17f264):
            author='external' if lo==0x17f264 else 'offset'
            slot,return_pc=(181,0x17f26c) if author=='external' else (179,0x17f25c)
            changed=exact(block,f'if (depth < kMaxDepth) unit_001F(c, {slot}u, depth + 1u);',
                'if (depth < kMaxDepth) { ps2::at1_effect_graph_cut::Scoped effect_cut(c, '
                f'ps2::at1_authored_effect_ingress::stage_{author}(c), true, ps2::at1_effect_graph_cut::Author::{author}); '
                f'unit_001F(c, {slot}u, depth + 1u); '
                f'if (c.pc == 0x{return_pc:08X}u) ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::{author}); }}')
            anchor=f'\nL_{return_pc:08X}:\n'
            changed=exact(changed,anchor,anchor+
                f'    ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::{author});\n')
        elif lo in (0x111928,0x111a4c):
            store='st128((c.r[14].w[0]) & ~15u, c.r[15]);'
            hook='offset_sprite_tag' if lo==0x111928 else 'special_surface_tag'
            changed=exact(block,store,store.replace('c.r[15]',
                f'ps2::at1_effect_graph_cut::{hook}(c,c.r[15])'))
        elif lo==0x3068b4:
            store='st64((c.r[13].w[0] + 56u), c.r[15].d[0]);'
            changed=exact(block,store,store.replace('c.r[15].d[0]',
                'ps2::at1_effect_graph_cut::external_regs(c,c.r[15].d[0])'))
        elif lo == 0x15806c:
            store='    st128((c.r[14].w[0]) & ~15u, c.r[15]);\n'
            changed=exact(block,store,store.replace('c.r[15]',
                'ps2::at1_effect_graph_cut::projected_wave_tag(c,c.r[15],c.r[14].w[0])'))
        elif lo == 0x15873c:
            start=block.index('    vu::mulabc4<0>(c.vu0, 15u, 20u, c.vu0.vf[4].w[0]);\n')
            end=block.index('    st128((c.r[14].w[0]) & ~15u, c.vu0.vf[6]);\n',start)
            # All architectural effects in this straight-line range are
            # owned by the cached result. Never skip the following SQ,
            # visibility tests, or the generated budget/continuation logic.
            changed=block[:start]+'    if (!ps2::at1_effect_graph_cut::reuse_projected_vertex(c)) {\n'+\
                ''.join('    '+line for line in block[start:end].splitlines(keepends=True))+'    }\n'+block[end:]
        elif lo == 0x1626e8:
            label='\nL_001626E8:\n'
            changed=exact(block,label,label+'    ps2::at1_battle_particle_ingress::record_rotated(c);\n')
        elif lo in (0x127f08,0x128210,0x1285c0):
            store='st64((c.r[13].w[0] + 8u), c.r[15].d[0]);'
            changed=exact(block,store,store.replace('c.r[15].d[0]',
                'ps2::at1_effect_graph_cut::projected_hse_regs(c,c.r[15].d[0])'))
        elif lo == 0x33d8c8:
            changed=block
            for offset in (56,72):
                store=f'st64((c.r[6].w[0] + {offset}u), c.r[5].d[0]);'
                changed=exact(changed,store,store.replace('c.r[5].d[0]',
                    'ps2::at1_effect_graph_cut::clear_address(c,c.r[5].d[0])'))
        else:
            store='st64((c.r[13].w[0] + 8u), c.r[15].d[0]);'
            rotated='true' if lo==0x126abc else 'false'
            regs='ps2::at1_effect_graph_cut::hse_regs(c,c.r[15].d[0])'
            if profile==QUALIFICATION:
                regs='ps2::at1_hse_pose_cut::regs(c,'+regs+','+rotated+')'
            changed=exact(block,store,store.replace('c.r[15].d[0]',regs))
        text=text.replace(block,changed,1)
    if name=='unit_001F.cpp':
        text=exact(text,'\nL_0017F24C:\n    c.budget -= 2;\n',
                   '\nL_0017F24C:\n    ps2::at1_effect_graph_cut::finish(c);\n    c.budget -= 2;\n')
        text=exact(text,'\nL_0017F1A8:\n    c.budget -= 2;\n',
                   '\nL_0017F1A8:\n    ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::mode5);\n    c.budget -= 2;\n')
    if name=='unit_0018.cpp':
        return PARTICLE_INGRESS+text
    if name=='unit_0009.cpp' and profile==QUALIFICATION:
        for pc, call in ((0x126328,'entry'),(0x126ea0,'appended'),(0x126ee4,'completion')):
            anchor=f'\nL_{pc:08X}:\n'
            text=exact(text,anchor,anchor+f'    ps2::at1_hse_pose_cut::{call}(c);\n')
        text='#include "at1_hse_pose_cut.hpp"\n'+text
    return OWNER+(INGRESS if name=='unit_001F.cpp' else '')+text


def plan(source, elf, *, profile=PRODUCTION):
    raw = elf.read_bytes()
    image = authenticate_elf(raw)  # also binds every byte of the dispatch/writer ELF
    if profile==QUALIFICATION:
        for pc, word in PARTICLE_ELF_WORDS.items():
            if unpack('<I',image.read(pc,4))[0] != word:
                raise ValueError(f'authored particle ELF word drift at {pc:#x}')
    # Authenticate the source authors and arithmetic helpers without
    # advertising unchanged files as transitions. The predecessor inventory
    # retains their complete content identities.
    for name in sorted(READ_ONLY):
        readonly=source/name
        if readonly.is_symlink() or not readonly.is_file():
            raise ValueError('authored effect AOT unit missing or symlinked: '+name)
        graph_unit(name,readonly.read_bytes().decode('ascii'),profile)
    files = {}
    for name in sorted(units_for(profile)):
        path=source/name
        if path.is_symlink() or not path.is_file():
            raise ValueError('authored effect AOT unit missing or symlinked: '+name)
        before=path.read_bytes()
        text=before.decode('ascii')
        after=(graph_unit(name,text,profile) if name in SCOPES else instrument_unit(name,text)).encode('ascii')
        files[name]=(before,after)
    return {'format':FORMAT,'slice':profile,'elf_sha256':digest(raw),
            'units':{n:{'before':digest(b),'after':digest(a)} for n,(b,a) in files.items()}},files


def apply(source, elf, output, expected, *, profile=PRODUCTION):
    receipt,files=plan(source,elf,profile=profile)
    if receipt!=expected:
        raise ValueError('authored effect AOT input binding drift')
    members=sorted(source.iterdir())
    if any(not m.is_file() or m.is_symlink() or m.name==RESULT for m in members):
        raise ValueError('invalid authored effect predecessor inventory')
    output.mkdir()
    for member in members:
        dst=output/member.name
        if member.name in files:
            dst.write_bytes(files[member.name][1])
        else:
            shutil.copy2(member,dst)
    (output/RESULT).write_text(json.dumps(receipt,indent=2)+'\n',encoding='utf-8')
    return receipt


def instrument(source, output, elf):
    binding,_=plan(source,elf)
    return apply(source,elf,output,binding)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=('snapshot','apply'))
    p.add_argument('--input',dest='source',required=True,type=Path)
    p.add_argument('--elf',required=True,type=Path)
    p.add_argument('--binding',required=True,type=Path)
    p.add_argument('--output',type=Path)
    p.add_argument('--qualification',action='store_true')
    a=p.parse_args()
    profile=QUALIFICATION if a.qualification else PRODUCTION
    if a.mode=='snapshot':
        binding,_=plan(a.source,a.elf,profile=profile)
        with a.binding.open('x',encoding='utf-8') as stream:
            json.dump(binding,stream,indent=2)
            stream.write('\n')
    elif a.output is None:
        p.error('apply requires --output')
    else:
        apply(a.source,a.elf,a.output,json.loads(a.binding.read_text(encoding='utf-8')),profile=profile)


if __name__=='__main__':
    main()
