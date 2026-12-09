"""Retire the unused SDK graphics component after every live source owner.

The two remaining HiP dependencies are source policies, not render state:
keep the CPU heap/plugin initialization and use the pinned boot alpha
policy for Micro records. Generic SDK DMA used by file-I/O Scratchpad
save/restore (channels 8/9) remains CPU functionality.
"""
from __future__ import annotations
from aot_stage import require_retail_elf as validate_elf
from aot_stage import replace_once as exact

from hashlib import sha256
import re


# Complete composed predecessors: no dormant graphic implementation
# remains behind a runtime condition or a successful no-op.
SPANS = {
    'unit_0001.cpp': (
        (0x10694c, 0x106a0c, 'retired', '05ed51bdc2c573ae2f01b4d99d0262984b61fde7269e15463cc82df4512761be'),
    ),
    'unit_0013.cpp': (
        (0x14ce04, 0x14ce24, 'movie_wait', '4d98937dffe6d51eacec08e63b1f4dd49a8ebd192a69e0bc854e30e6f5b45e49'),
        (0x14ee60, 0x14ee84, 'retired', '93fc032d0735c3eec5441dd03c4f79f37f8c3866efe620694aef3011e8109bed'),
        (0x14ef5c, 0x14efe4, 'model_init', 'f09834a2c25d38bef8bcf7feaa544f75ebe13ffc4bd2fdafafbfc4b47b9f9676'),
        (0x14fd2c, 0x14fda8, 'retired', '31c1d6e21df49d5236d982bd595ff381ae698b2c80e26181804f88e92e42232e'),
    ),
    'unit_0018.cpp': (
        (0x161bc0, 0x161da8, 'retired', 'fcfd325f2d700c0a2b39b1c3078c1cfef3050c8b1b9b3e42c9c1b6f11efc4540'),
    ),
    'unit_0083.cpp': (
        (0x30c354, 0x30c360, 'menu_wait', 'c089a13f6fda2a5f2cb4edbd02742056bfb90b081ee4499dcedab665ce2cf9ef'),
    ),
    'unit_008B.cpp': (
        (0x32d100, 0x32e770, 'retired', 'e12e8817aedbd7f3358682ae422a74042e3133d477d164704e8bae4261413511'),
        (0x32fae0, 0x32fc18, 'retired', 'f2a1781bdcd296c6034c55c5d78b262ef7a53ae29204a701f96af0cde0963565'),
    ),
    'unit_008C.cpp': (
        (0x330100, None, 'retired', '61f1fe950a21a011c81657b4f0910e16807df03fcdafd9bf397ada089cd619ef'),
    ),
    'unit_008D.cpp': (
        (0x3340b8, 0x335e78, 'retired', '16549962969bb93ea09750a986e9926c9026db5650f7f8044d0d89c407ac6b28'),
        (0x335fb8, 0x3360d0, 'model_common', '976ef09711414b4c9352e591de0b6f79de0b247507aab99fffc3fcdded7e1e9c'),
    ),
    'unit_008F.cpp': (
        (0x33dd00, 0x33e018, 'retired', '381e15faa04885f3f7730681cba7070389625f9f7e610f1f3cfd8eb8684caf53'),
        (0x33e018, 0x33e200, 'retired', '2f841b69eaae2b6375817987891b7db6b1830ea32b7587d4f4290b55d69c717c'),
        (0x33e340, 0x33e4c0, 'retired', 'ec9a745ca128295827ee8243d00c592ab81afbee536c885c3fae2d3fc3eaaeba'),
    ),
    'unit_0090.cpp': (
        (0x3405d0, 0x3409e8, 'retired', '3fbc01cf5525f27fe72d49539a01013fb96cda478d0e81fcf79f6e6e0b4819aa'),
    ),
}


NS = 'ps2::graphics_sdk_source'


def block(text, first, last):
    marker=f'L_{first:08X}:\n'
    if text.count(marker)!=1:raise ValueError('SDK source start changed')
    a=text.index(marker)
    end=f'L_{last:08X}:\n' if last is not None else '\n}'
    b=text.index(end,a+len(marker))
    return text[a:b]


def instrument_unit(name, text, elf):
    if name not in SPANS:return text
    validate_elf(elf)
    for first,last,kind,pin in SPANS[name]:
        old=block(text,first,last)
        if sha256(old.encode()).hexdigest()!=pin:
            raise ValueError(f'complete composed SDK source changed at {first:#x}')
        if kind=='retired':
            labels=re.findall(r'^L_([0-9A-F]{8}):$',old,re.M)
            new=''.join(f'L_{label}:\n' for label in labels)
            new+='    throw std::runtime_error("Retired graphics SDK entry");\n'
        elif kind in ('movie_wait','menu_wait'):
            new=exact(old,f'L_{first:08X}:\n',f'L_{first:08X}:\n    {NS}::require_source();\n')
            # This call polled VIF/GIF DMA and VU status only. Movie decode,
            # audio/input callbacks and the menu's frame/vblank calls remain.
            call=next(line for line in new.splitlines(True) if '0x0033DD00u' in line)
            new=exact(new,call,'')
            if kind=='movie_wait':
                new=exact(new,'    c.r[4].d[0] = 0ull + 0ull;\n','')
            else:
                new=f'L_0030C354:\n    {NS}::require_source();\n    c.budget-=3;\n'
        elif kind=='model_init':
            new=exact(old,'L_0014EF5C:\n',f'L_0014EF5C:\n    {NS}::require_source();\n')
            # Retain the real CPU arena and HiP plugin registration. Only
            # the second allocation, used solely for graphics lists, goes.
            packet_init=block(new,0x14ef7c,0x14ef90)
            new=exact(new,packet_init,'L_0014EF7C:\n    c.budget-=5;\n    goto L_0014EF90;\n')
        elif kind=='model_common':
            new=exact(old,'L_00335FB8:\n',f'L_00335FB8:\n    {NS}::require_source();\n')
            call=next(line for line in new.splitlines(True) if '0x00330DD8u' in line)
            new=exact(new,call,'    c.r[16].d[0]=c.r[4].d[0];\n')
            new=exact(new,'    c.r[7].d[0] = c.r[2].d[0] + 0ull;\n','')
            alpha='''    c.r[2].d[0] = ld64((c.r[7].w[0] + 56u));
    c.r[2].d[0] = c.r[2].d[0] >> 5;
    c.r[2].d[0] = c.r[2].d[0] & 1ull;
    c.r[2].d[0] = c.r[2].d[0] << 32;
    c.r[2].d[0] = static_cast<std::uint64_t>(c.r[2].sd[0] >> 32);
'''
            new=exact(new,alpha,'    c.r[2].d[0]=(ps2::graphics_boot_source::model_attributes()>>5)&1u;\n')
            new=exact(new,'    c.r[2].d[0] = ld64((c.r[7].w[0] + 56u));\n',
                      '    c.r[2].d[0]=ps2::graphics_boot_source::model_attributes();\n')
        else:raise ValueError('unknown native SDK owner')
        text=exact(text,old,new)
    header='#include "at1_graphics_sdk_source.hpp"\n' if name in ('unit_0013.cpp','unit_0083.cpp','unit_008D.cpp') else '#include <stdexcept>\n'
    return header+text


# A span without a final label runs to the end of its 16 KiB translation unit.
RETIRED = tuple((first, last if last is not None else (first | 0x3fff) + 1)
                for spans in SPANS.values() for first, last, kind, _ in spans if kind == 'retired')
