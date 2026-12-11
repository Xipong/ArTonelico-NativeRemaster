"""Carry camera authority from decoded projector loads to native effects.

Only writes to the four projector lanes retire the thread's binding. A full
source context load establishes new authority once, after all four columns
have arrived. Reads and unrelated VU calculations require no tracking work.
"""
from __future__ import annotations

import re

from aot_stage import require_retail_elf


INVALIDATE = 'ps2::effect_camera::invalidate(c); '
# All codegen spellings that can write VF20..23, including masked writes.
# Accumulator operations have no VF destination and are deliberately absent.
WRITE = re.compile(
    r'ld128\([^\n;]*, c\.vu0\.vf\[2[0-3]\]\);'
    r'|c\.vu0\.vf\[2[0-3]\]\s*=\s*[^;]+;'
    r'|vu::(?:(?:add|sub|madd|msub|max|mini?|mul)(?:bc)?4?(?:<[01]>)?'
    r'|(?:move|mr32|itof|ftoi|abs|opmsub)4?|mfir|apply)'
    r'\(c\.vu0, \d+u, 2[0-3]u[^;]*;'
    r'|lqc2_vu\(c, \d+u, 2[0-3]u[^;]*;'
    r'|vcallms\(c,[^;]*;'
    # These native source replacements also write the same lanes.
    r'|ps2::field_camera::load_floor_basis\(c\);'
    r'|ps2::at1_qmap_atlas::prepare_field_world_camera\(c\);'
)


def load_group(invalidated=True):
    prefix=re.escape(INVALIDATE) if invalidated else ''
    return ''.join(
        rf'    {prefix}ld128\(\(c\.r\[15\]\.w\[0\]'
        +(rf' \+ {16*i}u' if i else '')
        +rf'\) & ~15u, c\.vu0\.vf\[{20+i}\]\);\n'
        for i in range(4))


def instrument_unit(name,text,elf):
    if 'effect_camera::' in text:raise ValueError('effect camera authority already translated')
    if not WRITE.search(text):return text
    require_retail_elf(elf)
    text=WRITE.sub(lambda m:INVALIDATE+m[0],text)
    # A contiguous context +208/+960 load is the exact source ABI. Preserve
    # its original four loads and one budget charge; capture authority once.
    context=re.compile(r'(?P<prefix>    set32\(c\.r\[15\], c\.r\[(?P<base>\d+)\]\.w\[0\] \+ (?P<offset>208|960)u\);\n)'
                       +rf'(?P<group>{load_group()})')
    def bind(match):
        return (match['prefix']+match['group'].replace(INVALIDATE,'')
                +f'    ps2::effect_camera::loaded(c,c.r[15].w[0]-{match["offset"]}u,'
                 f'{str(match["offset"]=="960").lower()});\n')
    text=context.sub(bind,text)
    # Opaque matrix loads retire a previous context once for the sequence.
    # They never become camera evidence even when their bytes happen to match.
    text=re.sub(load_group(),lambda m:'    '+INVALIDATE.rstrip()+'\n'+m[0].replace(INVALIDATE,''),text)
    return '#include "at1_effect_camera.hpp"\n'+text
