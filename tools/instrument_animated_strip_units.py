"""Native animated-strip geometry and projection retain the source event order."""
from __future__ import annotations

from aot_stage import replace_once as once, require_retail_elf, retired_labels, source_block as block
import re

SPANS=(
    (0x168de8,0x168e94),
    (0x168e94,0x168fb8),
    (0x169470,0x16a658),
    (0x16a658,0x16b9f4),
    (0x16b9f4,0x16badc),
    (0x16badc,0x16bc38),
    (0x16bc38,0x16bd04),
    (0x16bd04,0x16bf54),
)


def retired(old,keep=()):
    return retired_labels(old, keep, 'ps2::animated_strip_source::retired_continuation();', always=True)


def native_calls(text,calls):
    # All source helpers that would re-enter VU0 are replaced at this
    # author's call sites. Angle normalization and list ordering remain EE.
    for unit,entry,call in calls:
        pattern=(rf'    \{{ c.r\[31\].sd\[0\] = static_cast<std::int32_t>\((0x[0-9A-F]+u)\); (.*?) '
                 rf'if \(depth < kMaxDepth\) unit_{unit:04X}\(c, {entry}u, depth \+ 1u\); else \{{.*?\}} '
                 rf'if \(c.pc != \1\) \[\[unlikely\]\] return; \}}')
        def replace(m):
            return f'    {{ c.r[31].sd[0]=static_cast<std::int32_t>({m[1]}); {m[2]} ps2::animated_strip_source::{call}; }}'
        text,count=re.subn(pattern,replace,text)
        if count!=1:raise ValueError(f'animated native math helper changed: {unit:x}/{entry}={count}')
    return text


def native_geometry(text):
    start=text.index('    set32(c.r[15], c.r[17].w[0] + 192u);',text.index('L_0016A290:\n'))
    stop=text.index('    c.r[15].d[0] = c.r[8].d[0] & 192ull;',start)
    text=(text[:start]+'    set32(c.r[15], c.r[17].w[0] + 192u);\n'
          '    ps2::animated_strip_source::color(c,c.r[15].w[0]);\n'
          '    set32(c.r[15], c.r[22].w[0] + 32u);\n'
          '    set32(c.r[14], c.r[29].w[0] + 160u);\n'
          '    set32(c.r[8],ps2::animated_strip_source::projected(c,c.r[14].w[0]));\n'+text[stop:])
    text=native_calls(text,((0xb,41,'bind_camera(c)'),(0xb,135,'rotate_xyz(c)'),
                            (0x90,167,'rotate(c,2)'),(0x90,170,'rotate(c,0)'),(0x90,173,'rotate(c,1)')))
    # Translation adds only the final column. The six identity column copies
    # surrounding it were self-copies and no longer create reads/writes.
    pattern=(r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[5\]\);\n'
             r'(?:    ld128\([^\n]+\n){3}'
             r'    vu::add4<1>\(c.vu0, 14u, 5u, 5u, 4u\);\n'
             r'(?:    st128\([^\n]+\n){3}'
             r'    st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[5\]\);\n')
    text,count=re.subn(pattern,lambda m:f'    ps2::strip_math::add3({m[3]},{m[2]},{m[1]});\n',text)
    if count!=2:raise ValueError('animated strip translation changed')
    # Each region binds two complete matrices then computes the four columns.
    pattern=(r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'(?:    ld128\([^\n]+\n){3}'
             r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[8\]\);\n'
             r'    vu::mulabc4<0>.*?'
             r'(?:    st128\(\(([^\n]+) \+ 48u\) & ~15u, c.vu0.vf\[9\]\);\n|'
             r'    vu::maddbc4<1>\(c.vu0, 15u, 19u, 7u, c.vu0.vf\[8\].w\[3\]\);\n)')
    def matrix(m):
        if m[3] is not None:return f'    ps2::strip_math::compose({m[3]},{m[1]},{m[2]});\n'
        return f'    ps2::animated_strip_source::capture_projection(c,{m[1]},{m[2]});\n'
    text,count=re.subn(pattern,matrix,text,flags=re.S)
    if count!=5:raise ValueError(f'animated strip matrix composition changed: {count}')
    before=('    vu::move4(c.vu0, 15u, 4u, 0u);\n'
            '    vu::mr32_4(c.vu0, 15u, 5u, 4u);\n'
            '    vu::mr32_4(c.vu0, 15u, 6u, 5u);\n'
            '    vu::mr32_4(c.vu0, 15u, 7u, 6u);\n')
    if text.count(before)!=3:raise ValueError('animated strip identity count changed')
    text=text.replace(before,'')
    pattern=r'    st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[([04567])\]\);\n'
    text,count=re.subn(pattern,lambda m:f'    ps2::strip_math::identity_column({m[1]},{3 if m[2]=="0" else 7-int(m[2])});\n',text)
    if count!=14:raise ValueError(f'animated strip constant points changed: {count}')
    if re.search(r'\bvu::|c\.vu0|\bcfc2\(|\bctc2\(',text):raise ValueError('animated strip retains architectural vector work')
    return text


def constant_geometry(text,constants):
    before=('    vu::move4(c.vu0, 15u, 4u, 0u);\n'
            '    vu::mr32_4(c.vu0, 15u, 5u, 4u);\n'
            '    vu::mr32_4(c.vu0, 15u, 6u, 5u);\n'
            '    vu::mr32_4(c.vu0, 15u, 7u, 6u);\n')
    text=once(text,before,'')
    pattern=r'    st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[([04567])\]\);\n'
    text,count=re.subn(pattern,lambda m:f'    ps2::strip_math::identity_column({m[1]},{3 if m[2]=="0" else 7-int(m[2])});\n',text)
    if count!=constants:raise ValueError('animated source constant geometry changed')
    return text


def spawn(old):
    text=once(old,'L_0016A658:\n','L_0016A658:\n    ps2::animated_strip_source::authenticate();\n')
    text=native_calls(text,((0x90,165,'identity(c)'),(0xb,135,'rotate_xyz(c)'),
                            (0x90,167,'rotate(c,2)'),(0x90,170,'rotate(c,0)'),(0x90,173,'rotate(c,1)')))
    pattern=(r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[5\]\);\n'
             r'(?:    ld128\([^\n]+\n){3}'
             r'    vu::add4<1>\(c.vu0, 14u, 5u, 5u, 4u\);\n'
             r'(?:    st128\([^\n]+\n){3}'
             r'    st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[5\]\);\n')
    text,count=re.subn(pattern,lambda m:f'    ps2::strip_math::add3({m[3]},{m[2]},{m[1]});\n',text)
    if count!=1:raise ValueError('animated emitter translation changed')
    pattern=(r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[5\]\);\n'
             r'    vu::add4<1>\(c.vu0, 14u, 4u, 4u, 5u\);\n'
             r'    st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n')
    text,count=re.subn(pattern,lambda m:f'    ps2::strip_math::add3({m[3]},{m[1]},{m[2]});\n',text)
    if count!=4:raise ValueError('animated emitter vector addition changed')
    pattern=(r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[4\]\);\n'
             r'(?:    ld128\([^\n]+\n){3}'
             r'    ld128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[8\]\);\n'
             r'    vu::mulabc4<0>.*?'
             r'    st128\(\(([^\n]+)\) & ~15u, c.vu0.vf\[9\]\);\n')
    text,count=re.subn(pattern,lambda m:f'    ps2::strip_math::transform({m[3]},{m[1]},{m[2]});\n',text,flags=re.S)
    if count!=2:raise ValueError('animated emitter point transform changed')
    text=constant_geometry(text,6)
    if re.search(r'\bvu::|c\.vu0',text):raise ValueError('animated emitter retains vector execution')
    return text


def direct(old):
    changed=once(old,'L_00169470:\n','L_00169470:\n    ps2::animated_strip_source::enter(c);\n')
    changed=once(changed,'c.r[29].w[0] - 352u','c.r[29].w[0] - 928u')
    changed=once(changed,'c.r[29].w[0] + 352u','c.r[29].w[0] + 928u')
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
    return native_geometry(changed)


def retained_source(old):
    changed=once(old,'L_0016BD04:\n','L_0016BD04:\n    ps2::animated_strip_source::authenticate();\n')
    changed=once(changed,'L_0016BD80:\n','L_0016BD80:\n    if(c.r[18].w[0]>=2u && c.r[18].w[0]<=4u)goto L_0016BE10;\n')
    changed=changed.replace('set32(c.r[15], ld32((c.r[17].w[0] + 48u)));','')
    start=changed.index('L_0016BE10:\n')
    stop=changed.index('    load_gprs64<16, 17, 18, 19, 31>(c, 29, 0);',start)
    tail=changed[start:stop]
    changed=(changed[:start]+'L_0016BE10:\n    ps2::animated_strip_source::retained_strip(c);\n'+
             changed[stop:]+retired(tail,{0x16be10}))
    return changed


UNITS = ('unit_001A.cpp',)


def instrument_unit(name,text,elf):
    if name not in UNITS:return text
    require_retail_elf(elf)
    for first,last in SPANS:
        old=block(text,first,last)
        if first==0x168de8:
            changed=constant_geometry(old,9)
            changed=once(changed,'L_00168DE8:\n','L_00168DE8:\n    ps2::animated_strip_source::authenticate();\n')
        elif first==0x168e94:changed=constant_geometry(old,11)
        elif first==0x169470:changed=direct(old)
        elif first==0x16a658:changed=spawn(old)
        elif first==0x16badc:
            changed='L_0016BADC:\n    ps2::animated_strip_source::update(c);return;\n'+retired(old,{first})
        elif first==0x16bd04:changed=retained_source(old)
        else:changed=old
        if '0x0010694Cu' in changed:raise ValueError('animated strip retained a transport drain')
        if sorted(re.findall(r'^(L_[0-9A-F]{8}):$',changed,re.M))!=sorted(re.findall(r'^(L_[0-9A-F]{8}):$',old,re.M)):
            raise ValueError('animated strip continuation set changed')
        text=once(text,old,changed)
    for label,call in (('L_00168E94','retire(c.r[4].w[0])'),('L_0016A900','born(c.r[18].w[0])')):
        text=once(text,label+':\n',label+':\n    ps2::animated_strip_source::'+call+';\n')
    text=once(text,'L_0016BCA0:\n','L_0016BCA0:\n    if(!c.r[15].d[0])ps2::animated_strip_source::retire(c.r[4].w[0]);\n')
    return '#include "at1_animated_strip_source.hpp"\n'+text
