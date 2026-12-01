"""Publish the animated 2F2944 ribbon from its original CPU/VU0 source."""
from __future__ import annotations

import hashlib
import re

from resource_profile import load_profile, validate_elf

FIRST,LAST=0x2f2944,0x2f3844
AOT_SHA256='becaeba3b3893fb1c229394fe3de34e4605194364d317e9cf166ce9db7173991'
ELF_SHA256='4f10c9398933dfb8450eb0d8e7a605394369693ff044f1d32afa2258beee46b9'


def block(text):
    first,last=f'L_{FIRST:08X}:\n',f'L_{LAST:08X}:\n'
    if text.count(first)!=1 or text.count(last)!=1 or text.index(first)>=text.index(last):
        raise ValueError('native ribbon source boundaries changed')
    return text[text.index(first):text.index(last)]


def instrument_unit(name,text,elf):
    if name!='unit_007C.cpp':return text
    image=validate_elf(elf,load_profile())
    old=block(text)
    if (hashlib.sha256(image.read(FIRST,LAST-FIRST)).hexdigest()!=ELF_SHA256 or
            hashlib.sha256(old.encode('ascii')).hexdigest()!=AOT_SHA256):
        raise ValueError('complete animated ribbon source changed')
    changed=old.replace('L_002F2944:\n','L_002F2944:\n    ps2::ribbon_source::enter(c);\n',1)
    changed=changed.replace('c.r[29].w[0] - 672u','c.r[29].w[0] - 832u',1)
    changed=changed.replace('c.r[29].w[0] + 672u','c.r[29].w[0] + 832u',1)
    anchor='    c.r[4].d[0] = c.r[18].d[0] + 0ull;\n'
    changed=changed.replace(anchor,'    if(c.r[21].w[0]>=2u && c.r[21].w[0]<=4u)goto L_002F2ED4;\n'+anchor,1)
    start=changed.index('L_002F2ED4:\n')
    stop=changed.index('L_002F2FAC:\n',start)
    setup=changed[changed.index('    set32(c.r[14], c.r[29].w[0] + 16u);',start):stop]
    # Keep the original initialization of source points and loop state. The
    # former capacity, cursor and tag work has no native output equivalent.
    setup=setup.replace('c.budget -= 42;','c.budget -= 50;')
    changed=(changed[:start]+'L_002F2ED4:\n'+setup+'    goto L_002F2FAC;\n'+
             'L_002F2EFC:\nL_002F2F04:\n    ps2::ribbon_source::retired_continuation();\n'+changed[stop:])
    start=changed.index('    set32(c.r[13], 0u + 96u);',changed.index('L_002F35B8:\n'))
    stop=changed.index('    set32(c.r[14], c.r[29].w[0] + 16u);',start)
    output=changed[start:stop]
    a=output.index('    set32(c.r[15], c.r[29].w[0] + 48u);')
    b=output.index('    st128((c.r[13].w[0]) & ~15u, c.vu0.vf[6]);',a)
    first=output[a:b]+'    ps2::ribbon_source::projected(c,0);\n'
    a=output.index('    set32(c.r[14], c.r[29].w[0] + 64u);',b)
    b=output.index('    st128((c.r[15].w[0]) & ~15u, c.vu0.vf[6]);',a)
    second=output[a:b]+'    ps2::ribbon_source::projected(c,1);\n'
    changed=(changed[:start]+'    ps2::ribbon_source::attributes(c);\n'+first+second+
             '    ps2::ribbon_source::complete_pair(c);\n'+changed[stop:])
    # The source reuses these registers later for game geometry; their removed
    # values were exclusively the transport reservation's vertex count.
    for line in (
            '    set32(c.r[15], c.r[23].w[0] << 1);\n',
            '    set32(c.r[22], c.r[15].w[0] + 2u);\n',
            '    c.r[19].d[0] = c.r[22].d[0] + 0ull;\n'):
        if changed.count(line)!=1:raise ValueError('ribbon output count changed')
        changed=changed.replace(line,'',1)
    changed=changed.replace('set32(c.r[15], c.r[19].w[0] << 1);','')
    if '0x0010694Cu' in changed or 'c.r[18].w[0] + 48u' in changed:
        raise ValueError('ribbon retained an obsolete transport boundary')
    before=re.findall(r'^(L_[0-9A-F]{8}):$',old,re.M)
    after=re.findall(r'^(L_[0-9A-F]{8}):$',changed,re.M)
    if sorted(before)!=sorted(after):raise ValueError('ribbon continuation set changed')
    return '#include "at1_ribbon_source.hpp"\n'+text.replace(old,changed,1)
