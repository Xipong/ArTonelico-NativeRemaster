"""Replace the authenticated HSE output leaves with completed source shapes.

The caller authenticates the complete retail/AOT body before invoking this
transform. Original fixed-point arithmetic and trigonometric callbacks remain;
all transport allocation, tags and SPR vertex writes are retired here.
"""
import re


def transform(text):
    def replace(old,new):
        nonlocal text
        if text.count(old)!=1:raise ValueError('HSE screen source boundary drift: '+old[:90])
        text=text.replace(old,new,1)
    for first,resume,end in ((0x126768,0x126784,0x126790),(0x126a94,0x126ab0,0x126abc)):
        start=text.index(f'L_{first:08X}:\n');stop=text.index(f'L_{end:08X}:\n',start)
        text=text[:start]+(
            f'L_{first:08X}:\n'
            f'L_{resume:08X}:\n')+text[stop:]
    for lo,hi,rotated in ((0x126790,0x1269f8,False),(0x126abc,0x126ea0,True)):
        start=text.index(f'L_{lo:08X}:\n');stop=text.index(f'L_{hi:08X}:\n',start)
        block=text[start:stop]
        color='    c.r[15].d[0] = ld8((c.r[18].w[0] + 116u));\n'
        if block.count(color)!=1:raise ValueError('HSE color source drift')
        block=(f'L_{lo:08X}:\n    ps2::hse_screen::begin(c,{str(rotated).lower()});\n'+block[block.index(color):])
        vertex_base=48
        def store(m):
            at=int(m[1]);value=m[2]
            owner='ps2::hse_screen::current(c)'
            if 32<=at<=44 and at%4==0:return f'{owner}.color[{(at-32)//4}]={value};'
            vertex=(at-vertex_base)//32;lane=(at-vertex_base)%32
            if vertex>= (4 if rotated else 2) or lane not in (0,4,16,20,24,28):
                raise ValueError('HSE native vertex source drift')
            if lane==28:return f'ps2::hse_screen::fog(c,{vertex},{value});'
            field={0:'u',4:'v',16:'x',20:'y',24:'z'}[lane]
            if field=='z':value=f'(({value})>>4)&0xffffffu'
            return f'{owner}.draw.vertices[{vertex}].{field}={value};'
        pattern=r'st32\(\(c\.r\[(?:12|13|17)\]\.w\[0\] \+ (\d+)u\), ([^;]+)\);'
        block,count=re.subn(pattern,store,block)
        if count!=(36 if rotated else 22):raise ValueError(f'HSE source stores drift: {lo:x} {count}')
        if not rotated:
            for i,at in enumerate((68,100)):
                before=f'ld32((c.r[12].w[0] + {at}u))'
                if block.count(before)!=1:raise ValueError('HSE source y adjustment drift')
                block=block.replace(before,f'ps2::hse_screen::current(c).draw.vertices[{i}].y')
        text=text[:start]+block+text[stop:]
    replace('L_00126EA0:\n','L_00126EA0:\n    ps2::hse_screen::finish(c);\n')
    start=text.index('L_00126328:\n');stop=text.index('L_00126F18:\n',start)
    source=text[start:stop].replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
    text=text[:start]+source+text[stop:]
    return '#include "at1_hse_screen.hpp"\n'+text
