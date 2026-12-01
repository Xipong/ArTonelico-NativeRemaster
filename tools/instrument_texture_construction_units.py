"""Publish the retail image constructors as owned images before SDK transport.

Both eager and deferred TIM constructors preserve the original CPU allocation
and palette conversion. Native publication owns image readiness; there is no
video-memory allocation, address or SDK envelope in a source descriptor.
"""
from __future__ import annotations

import hashlib
import re
import struct

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
SPANS = {
    'unit_0002.cpp': (
        (0x109a8c, 0x109c24, '93b33e155e687b1850635ee8d04edeb7db2ed9889719fc059df15c298d5b1054'),
        (0x109c24, 0x109d88, '6f6fbd5a928b7500b6534f8b77aa63b1353a2f09157cffae9224bb3239ee0aa9'),
        (0x109d88, 0x109e94, 'dd284912258f01dd8848f683ab8fd9837806d21d1996c169774b345e6d53d74f'),
        (0x109e94, 0x109f70, 'd8ce69411818dc60426f612837fc3247930dc291b799c063e82aa857c221b813'),
        (0x10a064, 0x10a234, '6b3dde1d759a177adc86cfdc9b3da7a3f316654a0656ad6cb036b13ede1f4cfd'),
        (0x10a234, 0x10a3a8, 'd94795d1088244d821f154d54fbef1381a5ff07e7f60a52f7e662f49287d9ba1'),
        (0x10ae48, 0x10b178, '195c04a8c2a3589473b2abeaf9bc50a24345649b0af07fafa368ef02de713600'),
    ),
    'unit_0003.cpp': (
        (0x10ca18, 0x10caa8, '56765feee779bf36ea70db75c83bef43934c2c4278ab098b14592fa7dbe70ed2'),
    ),
}
# All other original callers belong to preceding preload, normalization and
# glyph migrations. There is no independent renderer entry behind TEXFLUSH.
FLUSH_CALLERS = (0x109bd0, 0x109e4c, 0x10a1e8, 0x10a610, 0x10a6d8,
                 0x10a778, 0x1317a8, 0x13194c)


def block(text, first, last):
    begin, end = f'L_{first:08X}:\n', f'L_{last:08X}:\n'
    if text.count(begin) != 1 or text.count(end) != 1 or text.index(begin) >= text.index(end):
        raise ValueError('native texture construction boundaries changed')
    return text[text.index(begin):text.index(end)]


def validate_elf(elf):
    if len(elf) != 9974324 or hashlib.sha256(elf).hexdigest() != ELF_SHA256:
        raise ValueError('native texture construction requires the pinned retail ELF')
    calls = []
    for offset, (word,) in enumerate(struct.iter_unpack('<I', elf[0x1000:0x1000+0x2df560])):
        if word >> 26 in (2, 3) and (word & 0x3ffffff)*4 == 0x10ca18:
            calls.append(0x100000+offset*4)
    if tuple(calls) != FLUSH_CALLERS:
        raise ValueError('source texture flush acquired another direct caller')
    # Actual source pointers live in allocated data; instruction integers are
    # not function pointers. The source loader never materializes this address.
    for first, last in ((0x3e6d30, 0x8fbc68), (0x8fc100, 0xa76a30), (0xa76b80, 0xa7a6b8)):
        for (word,) in struct.iter_unpack('<I', elf[first-0xff000:last-0xff000]):
            if word & 0x1fffffff == 0x10ca18:
                raise ValueError('source texture flush acquired an indirect caller')


def cut(text, first, last, replacement):
    old = block(text, first, last)
    labels = re.findall(r'^(L_[0-9A-F]{8}):$', old, re.M)
    value = labels[0]+':\n'+replacement
    if len(labels) > 1:
        value += ''.join(label+':\n' for label in labels[1:])
        value += '    ps2::texture_construction_source::retired_continuation();\n'
    return text.replace(old, value, 1)


def instrument_unit(name, text, elf):
    if name not in SPANS:
        return text
    validate_elf(elf)
    for first, last, expected in SPANS[name]:
        old = block(text, first, last)
        if hashlib.sha256(old.encode()).hexdigest() != expected:
            raise ValueError(f'complete texture constructor changed: {first:#x}')
    if name == 'unit_0003.cpp':
        text = cut(text, 0x10ca18, 0x10caa8,
                   '    ps2::texture_construction_source::retired_continuation();\n')
        return '#include "at1_texture_construction_source.hpp"\n'+text

    # Keep CPU storage and palette conversion. The old palette allocator did
    # not own those bytes, and its result is not a native resource identity.
    for first,last in ((0x109ae4,0x109b0c),(0x109de4,0x109dec),(0x10a124,0x10a12c)):
        old=block(text,first,last)
        call=next(line for line in old.splitlines(True) if
                  '0x00101414u' in line or '0x0010CF40u' in line)
        text=text.replace(old,old.replace(call,''),1)
    old=block(text,0x109b0c,0x109b28)
    store='    st32((c.r[16].w[0] + 4u), c.r[2].w[0]);\n'
    if old.count(store)!=1:raise ValueError('source palette allocation result changed')
    text=text.replace(old,old.replace(store,''),1)
    text = cut(text, 0x109b60, 0x109b90,
               '    c.budget-=2;\n    if(c.r[18].w[0]==256u)goto L_00109B90;\n    goto L_00109BF8;\n')
    text = cut(text, 0x109b9c, 0x109bf8,
               '    c.r[17].d[0]=c.r[2].d[0];\n    --c.budget;\n    goto L_00109BF8;\n')
    text = cut(text, 0x109cec, 0x109d24,
               '    c.budget-=3;\n'
               '    if(c.r[17].w[0]==256u)goto L_00109D24;\n    goto L_00109D5C;\n')
    text = cut(text, 0x109d30, 0x109d5c,
               '    c.r[18].d[0]=c.r[2].d[0];\n    --c.budget;\n    goto L_00109D5C;\n')
    text = cut(text, 0x109dec, 0x109e74,
               '    --c.budget;\n    goto L_00109E74;\n')
    text = cut(text, 0x109ef0, 0x109f50,
               '    --c.budget;\n    goto L_00109F50;\n')
    for first, last, keep_budget, target in ((0x10a12c, 0x10a1dc, 32, 'L_0010A1DC'),
                                           (0x10a2f4, 0x10a388, 26, 'L_0010A388')):
        text=cut(text,first,last,
            '    st64(c.r[16].w[0]+32u,ps2::texture_construction_source::sampler_policy(c.r[16].w[0]));\n'
            f'    c.budget-={keep_budget};\n    goto {target};\n')
    text = cut(text, 0x10a1dc, 0x10a214,
               '    st32(c.r[16].w[0]+96u,c.r[20].w[0]);\n    c.budget-=3;\n'
               '    ps2::texture_construction_source::image(c,c.r[16].w[0]);\n'
               '    goto L_0010A214;\n')
    # All pointer/ownership stores precede publication, so later native users
    # observe the same completed constructor revision as its source caller.
    for pc, store, call in (
        (0x109bf8, '    st32((c.r[16].w[0] + 92u), c.r[17].w[0]);\n',
         'palette(c,c.r[16].w[0],c.r[18].w[0],c.r[20].w[0])'),
        (0x109e74, '    st32((c.r[16].w[0] + 100u), c.r[19].w[0]);\n',
         'palette(c,c.r[16].w[0],c.r[18].w[0],1u)'),
    ):
        start = text.index(f'L_{pc:08X}:\n')
        at = text.index(store, start)+len(store)
        text = text[:at]+'    ps2::texture_construction_source::'+call+';\n'+text[at:]
    # 113B74 invokes 10AE48 for FONT01.TIM during source UI initialization.
    # Keep the actual CT16 expansion, channel/alpha conversion, allocation,
    # source palette reorder and ownership stores. Publish the completed CPU
    # palette under its descriptor owner without a physical placement pass.
    text=cut(text,0x10ae9c,0x10aee8,
             '    c.r[21].d[0]=c.r[2].d[0];\n'
             '    c.r[23].d[0]=ps2::texture_construction_source::begin_conversion(c.r[17].w[0]);\n'
             '    c.budget-=3;\n    goto L_0010AEE8;\n')
    text=cut(text,0x10b050,0x10b078,
             '    st16(c.r[17].w[0]+28u,static_cast<std::uint16_t>(ld16(c.r[17].w[0]+28u)*2u));\n'
             '    c.budget-=4;\n    goto L_0010B078;\n')
    old=block(text,0x10b078,0x10b0e0)
    end='    c.budget -= 26;\n'
    if old.count(end)!=1:raise ValueError('converted source palette policy changed')
    text=text.replace(old,'L_0010B078:\n'
        '    st16(c.r[17].w[0]+10u,0);\n'
        '    st64(c.r[17].w[0]+32u,ps2::texture_construction_source::sampler_policy(c.r[17].w[0]));\n'+
        old[old.index(end):],1)
    text = cut(text, 0x10b0e0, 0x10b144,
               '    c.r[21].d[0]=c.r[2].d[0];\n'
               '    st32(c.r[17].w[0]+100u,c.r[21].w[0]);\n'
               '    c.budget-=3;\n    goto L_0010B144;\n')
    store = '    st32((c.r[17].w[0] + 92u), c.r[21].w[0]);\n'
    at = text.index(store, text.index('L_0010B144:\n'))+len(store)
    text = text[:at]+('    if(c.r[23].w[0])\n'
        '        ps2::texture_construction_source::converted_palette(c,c.r[17].w[0],c.r[18].w[0]);\n')+text[at:]
    for first, _, _ in SPANS[name]:
        label = f'L_{first:08X}:\n'
        activation=('authenticate()' if first==0x10ae48 else
                    f'begin(c.r[5].w[0],{int(first<0x109f70)}u)')
        text = text.replace(label, label+f'    ps2::texture_construction_source::{activation};\n', 1)
    return '#include "at1_texture_construction_source.hpp"\n'+text
