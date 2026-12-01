"""Keep the animated strip's source projection/sort and publish native vertices."""
from __future__ import annotations

import hashlib
import re

from resource_profile import load_profile, validate_elf

SPANS=(
    (0x169470,0x16a658,'a07c5b66a6fa27273cef1d8bfeca6220af0b08ea4c6dd55b3af83f56a3a2ad03',
     '145c82b37c6d391f2cd195f3c40aa0c59814932e1f3b4c3b1357e441b7bc3ec7'),
    (0x16bd04,0x16bf54,'331cdc00f91835ec1aee35550cb050c522eed8eae885f4acbe0262b1683d9a92',
     'ba0b0fb059aca6d74c7763d550830662da3f995cd81f1607da8b4112ce288873'),
)


def block(text,first,last):
    begin,end=f'L_{first:08X}:\n',f'L_{last:08X}:\n'
    if text.count(begin)!=1 or text.count(end)!=1 or text.index(begin)>=text.index(end):
        raise ValueError('animated strip source boundaries changed')
    return text[text.index(begin):text.index(end)]


def retired(old,keep=()):
    labels=[label for label in re.findall(r'^(L_[0-9A-F]{8}):$',old,re.M) if int(label[2:],16) not in keep]
    return ''.join(label+':\n' for label in labels)+'    ps2::animated_strip_source::retired_continuation();\n'


def once(text,old,new):
    if text.count(old)!=1:raise ValueError('animated strip source expression changed')
    return text.replace(old,new,1)


def direct(old):
    changed=once(old,'L_00169470:\n','L_00169470:\n    ps2::animated_strip_source::enter(c);\n')
    changed=once(changed,'c.r[29].w[0] - 352u','c.r[29].w[0] - 512u')
    changed=once(changed,'c.r[29].w[0] + 352u','c.r[29].w[0] + 512u')
    changed=once(changed,'    st32((c.r[29].w[0] + 248u), 0u);\n','')
    anchor='    set32(c.r[5], ld32((c.r[29].w[0] + 252u)));\n'
    changed=changed.replace(anchor,'    if(ld32(c.r[29].w[0]+252u)>=2u && ld32(c.r[29].w[0]+252u)<=4u) {c.r[15].d[0]=32768;goto L_00169584;}\n'+anchor,1)
    changed=once(changed,'L_00169728:\n','L_00169728:\n    ps2::animated_strip_source::begin(c);\n')
    start=changed.index('    set32(c.r[15], c.r[23].w[0] << 1);',changed.index('L_00169728:\n'))
    stop=changed.index('L_0016980C:\n',start)
    envelope=changed[start:stop]
    changed=(changed[:start]+'    c.budget -= 44;\n    st32((c.r[29].w[0] + 268u), 0u);\n'
             '    goto L_0016980C;\n'+retired(envelope)+changed[stop:])
    for before,after in (
        ('    st128((c.r[22].w[0]) & ~15u, c.r[8]);','    ps2::animated_strip_source::texture_coordinates(c);'),
        ('    st32((c.r[22].w[0]), c.f[0]);','    ps2::animated_strip_source::texture_s(c);'),
        ('    st128((c.r[14].w[0]) & ~15u, c.vu0.vf[5]);','    ps2::animated_strip_source::color(c);'),
        ('    st128((c.r[15].w[0]) & ~15u, c.vu0.vf[6]);','    ps2::animated_strip_source::projected(c);'),
        ('    st32((c.r[22].w[0] + 44u), c.r[15].w[0]);','    ps2::animated_strip_source::clipped(c,true);'),
        ('    c.f[0] = ld32((c.r[22].w[0] + 44u));','    c.f[0] = ps2::animated_strip_source::depth_key(c);'),
        ('    st32((c.r[22].w[0] + 44u), 0u);','    ps2::animated_strip_source::clipped(c,false);'),
        ('    { const bool t = 0ull == 0ull; set32(c.r[22], c.r[22].w[0] + 48u);  if (t) { goto L_0016A464; } }',
         '    ps2::animated_strip_source::complete(c);\n    goto L_0016A464;'),
    ):changed=once(changed,before,after)
    start=changed.index('    c.r[15].d[0] = c.r[23].d[0] | 32768ull;',changed.index('L_0016A468:\n'))
    stop=changed.index('L_0016A4B4:\n',start)
    changed=changed[:start]+'    c.budget -= 7;\n    goto L_0016A4C8;\n'+changed[stop:]
    before=block(changed,0x16a4cc,0x16a4f4)
    changed=once(changed,before,'L_0016A4CC:\n    set32(c.r[15], ld32((c.r[17].w[0] + 20u)));\n    c.budget -= 10;\n')
    return changed


def retained_source(old):
    changed=once(old,'L_0016BD04:\n','L_0016BD04:\n    ps2::animated_strip_source::authenticate();\n')
    changed=once(changed,'L_0016BD80:\n','L_0016BD80:\n    if(c.r[18].w[0]>=2u && c.r[18].w[0]<=4u)goto L_0016BE10;\n')
    changed=changed.replace('set32(c.r[15], ld32((c.r[17].w[0] + 48u)));','')
    start=changed.index('L_0016BE10:\n')
    stop=changed.index('    c.r[16].d[0] = ld64((c.r[29].w[0]));',start)
    tail=changed[start:stop]
    changed=(changed[:start]+'L_0016BE10:\n    ps2::animated_strip_source::retained_strip(c);\n'+
             changed[stop:]+retired(tail,{0x16be10}))
    return changed


def instrument_unit(name,text,elf):
    if name!='unit_001A.cpp':return text
    image=validate_elf(elf,load_profile())
    for first,last,aot,code in SPANS:
        old=block(text,first,last)
        if hashlib.sha256(old.encode('ascii')).hexdigest()!=aot or hashlib.sha256(image.read(first,last-first)).hexdigest()!=code:
            raise ValueError(f'complete animated strip source changed: {first:#x}')
        changed=direct(old) if first==0x169470 else retained_source(old)
        if '0x0010694Cu' in changed:raise ValueError('animated strip retained a transport drain')
        if sorted(re.findall(r'^(L_[0-9A-F]{8}):$',changed,re.M))!=sorted(re.findall(r'^(L_[0-9A-F]{8}):$',old,re.M)):
            raise ValueError('animated strip continuation set changed')
        text=once(text,old,changed)
    return '#include "at1_animated_strip_source.hpp"\n'+text
