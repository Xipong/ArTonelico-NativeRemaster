"""Retire the remaining source primitive outputs after native observers bind.

Projection, clipping, resource callbacks and native scene ownership retain their
original order. Complete authored values replace the former output storage.
"""

from aot_stage import source_block_with_newline as body
from aot_stage import replace_once as exact
from aot_stage import require_retail_elf, retired_labels

UNITS = ('unit_0003.cpp', 'unit_0004.cpp', 'unit_0009.cpp', 'unit_000A.cpp', 'unit_000B.cpp')


def interval(text,lo,hi):
    if hi in (0x110000,0x128000):
        return text[text.index(f'\nL_{lo:08X}:\n'):text.rindex('\n}\n\n}')+1]
    return body(text,lo,hi)


def keep_prefix(block,first):
    # Keep the native source ownership hooks before the old allocation.
    return block[:block.index(first)]


def retire(old,keep):
    return retired_labels(old, keep, 'throw std::runtime_error("Retired primitive graphics continuation");',
                          leading_newline=True)


def instrument_unit(name,text,elf):
    if name not in UNITS:return text
    require_retail_elf(elf)
    if name=='unit_0003.cpp':
        for lo,hi,method in ((0x10f0e8,0x10f374,'border'),(0x10f4f8,0x10f6a4,'strip')):
            old=body(text,lo,hi)
            new=f'\nL_{lo:08X}:\n    ps2::at1_primitive_source::{method}(c);\n    return;\n'
            text=exact(text,old,new+retire(old,{lo}))
        # These retail routines have no direct callers or function pointers.
        # Remove their output implementation with the live source cutover.
        for lo,hi in ((0x10f374,0x10f4f8),(0x10f7e0,0x10fa88),
                      (0x10fa88,0x10fd8c),(0x10fd8c,0x110000)):
            old=interval(text,lo,hi)
            text=exact(text,old,retire(old,set()))
    elif name=='unit_0004.cpp':
        old=body(text,0x110000,0x110080)
        text=exact(text,old,retire(old,set()))
        whole=body(text,0x1120b8,0x1122a8)
        changed=whole
        lo=changed.index('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00950000u);')
        hi=changed.index('    set32(c.r[14], ld32((c.r[5].w[0] + 144u)));',lo)
        changed=changed[:lo]+changed[hi:]
        old=changed[changed.index('\nL_001121A4:'):]
        tail=old[old.index('    c.r[16].d[0] = ld64((c.r[29].w[0] + 16u));'):]
        new='\nL_001121A4:\n    ps2::at1_primitive_source::stq(c);\n'+tail
        changed=exact(changed,old,new+retire(old,{0x1121a4}))
        changed=changed.replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
        text=exact(text,whole,changed)
    elif name=='unit_000B.cpp':
        whole=body(text,0x12cd90,0x12d158)
        old=body(whole,0x12cf58,0x12d0ac)
        new='\nL_0012CF58:\n    ps2::at1_primitive_source::fog_strip(c);\n    goto L_0012D134;\n'
        changed=exact(whole,old,new+retire(old,{0x12cf58}))
        changed=changed.replace('set32(c.r[15], ld32((c.r[17].w[0] + 48u)));','')
        text=exact(text,whole,changed)
    elif name=='unit_0009.cpp':
        old=interval(text,0x127ee0,0x128000)
        prefix=keep_prefix(old,'    set32(c.r[15], c.r[15].w[0] + 7u);')
        resume=keep_prefix(old[old.index('\nL_00127EFC:'):],'    set32(c.r[15], 0u + 7u);')
        emit=('    ps2::at1_primitive_source::projected_hse(c,ps2::at1_primitive_source::HseShape::rectangle);\n'
              '    [[clang::musttail]] return unit_000A(c, 26u, depth);\n')
        text=exact(text,old,prefix+emit+resume+emit+retire(old,{0x127ee0,0x127efc}))
        text=text.replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));  goto L_00127EE0;','goto L_00127EE0;')
        # The sole remaining preload belongs to this part's old allocation.
        text=text.replace('L_00127EDC:\n    set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','L_00127EDC:')
    else:
        old=body(text,0x128000,0x128080)
        text=exact(text,old,retire(old,set()))
        for lo,resume,hi,shape in ((0x1281e4,0x128200,0x12832c,'strip'),(0x128598,0x1285b4,0x128728,'rotated_strip')):
            old=body(text,lo,hi)
            prefix=keep_prefix(old,'    set32(c.r[15], c.r[15].w[0] + 11u);')
            resumed=keep_prefix(old[old.index(f'\nL_{resume:08X}:'):],'    set32(c.r[15], 0u + 11u);')
            emit=(f'    ps2::at1_primitive_source::projected_hse(c,ps2::at1_primitive_source::HseShape::{shape});\n'
                  '    goto L_00128728;\n')
            text=exact(text,old,prefix+emit+resumed+emit+retire(old,{lo,resume}))
        # Their material loaders still run; the old transport counter is gone.
        lo=text.index('\nL_00128000:');hi=text.index('\nL_001287D8:')
        source=text[lo:hi].replace('set32(c.r[15], ld32((c.r[16].w[0] + 48u)));','')
        text=text[:lo]+source+text[hi:]
    return '#include "at1_primitive_source.hpp"\n'+text
