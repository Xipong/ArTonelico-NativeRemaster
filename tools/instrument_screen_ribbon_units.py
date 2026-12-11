"""Own ribbon geometry natively while retaining the source animation scheduler."""
from __future__ import annotations

import re

from aot_stage import require_retail_elf, source_block

FIRST,LAST=0x2f2944,0x2f3844
LIFETIME=(0x2f26dc,0x2f2944)


def block(text):
    return source_block(text, FIRST, LAST)


UNITS = ('unit_007C.cpp',)


def native_geometry(text):
    # These are complete mathematical regions, not rewritten instruction
    # helpers. No architectural vector values escape the source author.
    pattern=(r'    \{ c.r\[31\].sd\[0\] = static_cast<std::int32_t>\((0x[0-9A-F]+u)\); (.*?) '
             r'if \(depth < kMaxDepth\) unit_0090\(c, 165u, depth \+ 1u\); else \{.*?\} '
             r'if \(c.pc != \1\) \[\[unlikely\]\] return; \}')
    text,count=re.subn(pattern,lambda m:f'    {{ c.r[31].sd[0]=static_cast<std::int32_t>({m[1]}); {m[2]} ps2::strip_math::identity(c.r[4].w[0]);c.budget-=10; }}',text)
    if count!=1:raise ValueError('ribbon native identity binding changed')
    pattern=(r'    ld128\(\(c.r\[14\].w\[0\]\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'.*?    st128\(\(c.r\[12\].w\[0\] \+ 48u\) & ~15u, c.vu0.vf\[9\]\);\n')
    text,count=re.subn(pattern,'    ps2::strip_math::compose(c.r[12].w[0],c.r[14].w[0],c.r[15].w[0]);\n',text,flags=re.S)
    if count!=2:raise ValueError('ribbon matrix construction changed')
    before=''.join(f'    ld128((c.r[15].w[0]{" + "+str(16*i)+"u" if i else ""}) & ~15u, c.vu0.vf[{20+i}]);\n' for i in range(4))
    if text.count(before)!=1:raise ValueError('ribbon projector binding changed')
    text=text.replace(before,'    ps2::ribbon_source::capture_projection(c,c.r[15].w[0]);\n')
    pattern=(r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'    vu::mulabc4<0>\(c.vu0, 15u, 20u, c.vu0.vf\[4\].w\[0\]\);\n'
             r'.*?    vu::ftoi4\(c.vu0, 3u, 6u, 5u, 0\);\n'
             r'    (st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[6\]\);|ps2::ribbon_source::projected\(c,([01])\);)\n')
    def projection(m):
        if m[4] is not None:return f'    ps2::ribbon_source::projected(c,{m[4]},{m[1]});\n'
        return f'    ps2::ribbon_source::project_to(c,{m[3]},{m[1]});\n'
    text,count=re.subn(pattern,projection,text,flags=re.S)
    if count!=6:raise ValueError('ribbon projection count changed')
    pattern=(r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[5\]\);\n'
             r'    vu::(add|sub)4<1>\(c.vu0, 14u, 4u, 4u, 5u\);\n'
             r'    st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n')
    text,count=re.subn(pattern,lambda m:f'    ps2::strip_math::add3({m[4]},{m[1]},{m[2]},{str(m[3]=="sub").lower()});\n',text)
    if count!=11:raise ValueError(f'ribbon edge construction changed: {count}')
    pattern=(r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[5\]\);\n'
             r'    vu::opmula4<0>\(c.vu0, 4u, 5u\);\n'
             r'    vu::opmsub4<0>\(c.vu0, 6u, 5u, 4u\);\n'
             r'    vu::sub4<1>\(c.vu0, 1u, 6u, 6u, 6u\);\n'
             r'    st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[6\]\);\n')
    text,count=re.subn(pattern,lambda m:f'    ps2::strip_math::cross3({m[3]},{m[1]},{m[2]});\n',text)
    if count!=1:raise ValueError('ribbon normal construction changed')
    pattern=(r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'    vu::mul4<0>\(c.vu0, 14u, 4u, 4u, 4u\);\n'
             r'    vu::addbc4<0>\(c.vu0, 8u, 4u, 4u, c.vu0.vf\[4\].w\[1\]\);\n'
             r'    vu::addbc4<1>\(c.vu0, 8u, 4u, 4u, c.vu0.vf\[4\].w\[2\]\);\n'
             r'    vu::sqrt\(c.vu0, c.vu0.vf\[4\].w\[0\]\);\n'
             r'    set32\(c.r\[8\], cfc2\(c, 22u\)\);\n')
    text,count=re.subn(pattern,lambda m:f'    set32(c.r[8],ps2::strip_math::length3({m[1]}));\n',text)
    if count!=5:raise ValueError(f'ribbon length construction changed: {count}')
    pattern=(r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'(    set32\(c.r\[8\], c.f\[(\d+)\]\);\n)'
             r'    c.vu0.vf\[5\] = c.r\[8\];\n'
             r'    vu::mulbc4<1>\(c.vu0, 14u, 4u, 4u, c.vu0.vf\[5\].w\[0\]\);\n'
             r'    st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n')
    text,count=re.subn(pattern,lambda m:m[2]+f'    ps2::strip_math::scale3({m[4]},{m[1]},c.f[{m[3]}]);\n',text)
    if count!=4:raise ValueError('ribbon edge length scaling changed')
    if re.search(r'\bvu::|c\.vu0|\bcfc2\(',text):raise ValueError('ribbon retains architectural vector work')
    return text


def instrument_unit(name,text,elf):
    if name not in UNITS:return text
    require_retail_elf(elf)
    old=block(text)
    changed=old.replace('L_002F2944:\n','L_002F2944:\n    ps2::ribbon_source::enter(c);\n',1)
    changed=changed.replace('c.r[29].w[0] - 672u','c.r[29].w[0] - 1024u',1)
    changed=changed.replace('c.r[29].w[0] + 672u','c.r[29].w[0] + 1024u',1)
    expired='    { const bool t = 0ull == 0ull; st32((c.r[5].w[0]), 0u);  if (t) { goto L_002F380C; } }'
    if changed.count(expired)!=1:raise ValueError('ribbon expiration author changed')
    changed=changed.replace(expired,'    ps2::ribbon_source::retired(c.r[5].w[0]);\n'+expired,1)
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
    changed=native_geometry(changed)
    before=re.findall(r'^(L_[0-9A-F]{8}):$',old,re.M)
    after=re.findall(r'^(L_[0-9A-F]{8}):$',changed,re.M)
    if sorted(before)!=sorted(after):raise ValueError('ribbon continuation set changed')
    text=text.replace(old,changed,1)
    old_lifetime=source_block(text,*LIFETIME)
    lifetime,count=re.subn(r'    st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[0\]\);\n',
        lambda m:f'    ps2::strip_math::identity_column({m[1]},3);\n',old_lifetime)
    if count!=3:raise ValueError('ribbon lifetime geometry changed')
    lifetime=lifetime.replace('L_002F26DC:\n','L_002F26DC:\n    ps2::ribbon_source::authenticate();\n',1)
    text=text.replace(old_lifetime,lifetime,1)
    for label,call in (('L_002F2754','retired'),('L_002F2784','born')):
        anchor=label+':\n'
        if text.count(anchor)!=1:raise ValueError('ribbon lifetime author changed')
        text=text.replace(anchor,anchor+f'    ps2::ribbon_source::{call}(c.r[4].w[0]);\n',1)
    return '#include "at1_ribbon_source.hpp"\n'+text
