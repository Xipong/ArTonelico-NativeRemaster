"""Complete source grids, projected polygons and sorted effect triangles."""
from hashlib import sha256
import re

ELF_SHA256='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
SPANS={
 'unit_0020.cpp':((0x181418,0x18213c,'395b28ae222b15df5efdb8582c85942e605027e1ef25c6918039b59935336107'),),
 'unit_0033.cpp':((0x1cc874,0x1ccfd0,'d515c120c335e482549d15d2569b4d7c3b71ad4e88bd7d6a7727e007ef4d2443'),),
 'unit_0037.cpp':((0x1df3ac,0x1dfa10,'04d5e45836cc32156169235a5b96ff646085fc9d79fd9c6a3fe0ff2c8a903800'),),
}


def part(text,first,last):
    a,b=f'L_{first:08X}:\n',f'L_{last:08X}:\n'
    if text.count(a)!=1 or text.count(b)!=1:raise ValueError('effect mesh source boundaries changed')
    return text[text.index(a):text.index(b)]


def retire(old,keep=()):
    labels=[pc for pc in re.findall(r'^L_([0-9A-F]{8}):$',old,re.M) if int(pc,16) not in keep]
    return ''.join(f'L_{pc}:\n' for pc in labels)+'    ps2::mesh_source::retired();\n'


def replace(text,first,last,new):
    old=part(text,first,last)
    keep={int(pc,16) for pc in re.findall(r'^L_([0-9A-F]{8}):$',new,re.M)}
    return text.replace(old,new+retire(old,keep),1)


def once(text,old,new):
    if text.count(old)!=1:raise ValueError('effect mesh source store changed')
    return text.replace(old,new,1)


def instrument_unit(name,text,elf):
    if name not in SPANS:return text
    if sha256(elf).hexdigest()!=ELF_SHA256:raise ValueError('effect mesh source ELF changed')
    for a,b,pin in SPANS[name]:
        if sha256(part(text,a,b).encode()).hexdigest()!=pin:raise ValueError(f'effect mesh AOT changed: {a:#x}')
    if name=='unit_0020.cpp':
        for first,last,cost,target in ((0x181b88,0x181bd4,15,0x181cbc),(0x181c74,0x181cbc,14,0x181cbc),
                                      (0x181e80,0x181f04,29,0x182028),(0x181fa8,0x182028,28,0x182028)):
            text=replace(text,first,last,f'L_{first:08X}:\n    c.budget-={cost};goto L_{target:08X};\n')
        text=replace(text,0x181cbc,0x181d30,
            'L_00181CBC:\n    ps2::mesh_source::grid_material(c,false);c.budget-=23;\n'
            '    c.r[11].d[0]=0;if(c.r[20].sd[0]<=0)goto L_00181DA8;\n'
            '    c.budget-=6;goto L_00181D30;\n')
        text=replace(text,0x181d30,0x181da8,
            'L_00181D30:\n    ps2::mesh_source::grid_section(c,false);\n'
            '    if(c.r[11].sd[0]<c.r[20].sd[0]) {\n'
            '        if(c.budget<0 && preempt(c)){c.pc=0x00181D30u|kUnwind;return;}goto L_00181D30;\n'
            '    }goto L_00181DA8;\n')
        text=replace(text,0x182028,0x182060,
            'L_00182028:\n    ps2::mesh_source::grid_material(c,true);c.budget-=10;\n'
            '    c.r[11].d[0]=0;if(c.r[22].sd[0]<=0)goto L_001820DC;\n'
            '    c.budget-=4;goto L_00182060;\n')
        text=replace(text,0x182060,0x1820dc,
            'L_00182060:\n    ps2::mesh_source::grid_section(c,true);\n'
            '    if(c.r[11].sd[0]<c.r[22].sd[0]) {\n'
            '        if(c.budget<0 && preempt(c)){c.pc=0x00182060u|kUnwind;return;}goto L_00182060;\n'
            '    }goto L_001820DC;\n')
        # Captured slot 4 owns a native surface. Its source selector chooses
        # that lease directly; image/palette residency has no role here.
        for pc,reg,target,cost in ((0x181adc,22,0x181cbc,43),(0x181dd0,23,0x182028,58)):
            text=once(text,f'L_{pc:08X}:\n',f'L_{pc:08X}:\n'
                '    if(c.r[14].w[0]-10002u<3u) {\n'
                f'        c.r[{reg}].d[0]=c.r[14].w[0]-10000u;c.budget-={cost};goto L_{target:08X};\n'
                '    }\n')
    elif name=='unit_0033.cpp':
        old=part(text,0x1cc874,0x1ccfd0)
        changed=once(old,'c.r[29].w[0] - 176u','c.r[29].w[0] - 336u')
        changed=once(changed,'c.r[29].w[0] + 176u','c.r[29].w[0] + 336u')
        changed=changed.replace('set32(c.r[15], ld32((c.r[19].w[0] + 48u)));','')
        changed=replace(changed,0x1cccfc,0x1ccd50,
            'L_001CCCFC:\n    c.r[10].d[0]=0;c.budget-=24;goto L_001CCE94;\n')
        changed=replace(changed,0x1ccdec,0x1cce5c,
            'L_001CCDEC:\n    c.r[10].d[0]=0;c.budget-=23;goto L_001CCE94;\n')
        stores=('    st128((c.r[10].w[0]) & ~15u, c.vu0.vf[4]);\n'
                '    st128((c.r[10].w[0] + 16u) & ~15u, c.vu0.vf[6]);\n'
                '    st128((c.r[10].w[0] + 32u) & ~15u, c.vu0.vf[7]);\n')
        changed=once(changed,stores,'    if(c.r[22].d[0]) {\n'+stores+
                     '    } else ps2::mesh_source::polygon_vertex(c);\n')
        changed=once(changed,'set32(c.r[10], c.r[10].w[0] + 48u);',
                     'if(c.r[22].d[0])set32(c.r[10],c.r[10].w[0]+48u);')
        changed=once(changed,'L_001CCF28:\n','L_001CCF28:\n    if(!c.r[22].d[0])ps2::mesh_source::polygon(c);\n')
        changed=once(changed,'L_001CCC48:\n','L_001CCC48:\n'
            '    if(!c.r[22].d[0] && ld32(c.r[29].w[0]+52u)-2u<3u) {\n'
            '        st32(c.r[29].w[0]+56u,0);c.r[10].d[0]=0;\n'
            '        c.budget-=c.r[17].w[0]==3u?55:53;goto L_001CCE94;\n'
            '    }\n')
        text=text.replace(old,changed,1)
    else:
        old=part(text,0x1df3ac,0x1dfa10)
        changed=once(old,'L_001DF800:\n','L_001DF800:\n    ps2::mesh_source::depth_effect::begin(c);\n')
        stores=('    st32((c.r[15].w[0] + 4u), c.r[5].w[0]);\n'
                '    st32((c.r[15].w[0] + 8u), c.r[16].w[0]);\n')
        changed=once(changed,stores,'    if(!ps2::mesh_source::depth_effect::tagged(c)) {\n'+stores+'    }\n')
        start=changed.index('    mmi::mult',changed.index('L_001DF89C:'))
        end=changed.index('    set32(c.r[16], c.r[16].w[0] + 1u);',start)
        changed=changed[:start]+('    if(ps2::mesh_source::depth_effect::tagged(c)) {\n'
            '        ps2::mesh_source::depth_effect::admit_tagged(c,c.r[16].w[0],c.r[14].w[0]);\n'
            '    } else {\n        ps2::mesh_source::depth_effect::note(c,c.r[16].w[0],c.r[14].w[0]);\n'+changed[start:end]+'    }\n')+changed[end:]
        text=text.replace(old,changed,1)
        text=replace(text,0x1df8ec,0x1df9cc,
            'L_001DF8EC:\n    if(ps2::mesh_source::depth_effect::current(c) || ps2::mesh_source::depth_effect::tagged(c))ps2::mesh_source::depth_effect::section(c);\n'
            '    else ps2::mesh_source::sorted_section(c);\n    goto L_001DF9CC;\n')
    for first,_,_ in SPANS[name]:
        text=once(text,f'L_{first:08X}:\n',f'L_{first:08X}:\n    ps2::mesh_source::authenticate();\n')
    return '#include "at1_mesh_source.hpp"\n'+text
