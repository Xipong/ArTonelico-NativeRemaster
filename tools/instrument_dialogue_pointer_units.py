#!/usr/bin/env python3
"""Add exact direct-AOT dialogue draw/input/lifetime seams to a FRESH owned output.

Compose after the text instrumenter. Pins both affected complete retail units;
unknown rewrites fail closed. No runtime, original generated input, or ELF writes.
The module observes native message births/close/free/reset, never draw-derived
lifetimes. Parent owns boot binding, modal arbitration and actual presentation.
"""
from __future__ import annotations
import argparse
import json
import re
from pathlib import Path
import struct
from instrument_fastboot_units import plain_path, read_inputs, sha
from aot_stage import publish

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
UNIT_SHA256 = {
    'unit_000F.cpp': '1906c1a609a5072574c26a225e2b30d93f13a4026809f4ebe65bd25c52229e85',
    'unit_0010.cpp': '1e8d3164c7e3be462823609f080ad5c6e70ba72e552fd7f4049e8a383d5407b7',
}
WORDS = {0x140188: 0x822f0002, 0x1401e0: 0x02c0202d, 0x1401ec: 0x0c044e2d,
         0x13ebbc: 0x81cf096a, 0x13ebcc: 0x8defea30, 0x13ebd0: 0x31ef6000,
         0x132510: 0x27bdfff0, 0x11700c: 0xc6a00010, 0x117154: 0x0c047f74,
         0x120e4c: 0x8d720004, 0x120ed4: 0x8fae0024}
# Actual stores, including delay slots: run callbacks only WHERE the original
# statement executes, not at a broad close-function entry that may match no slot.
LIFETIME = (
    (0x13eb64, 0x13eb50, 0x13eb68, 15, 'st16', 30, 0),
    (0x13ec2c, 0x13ec28, 0x13ec30, 17, 'st16', 20, 0),
    (0x13ee40, 0x13ee3c, 0x13ee64, 15, 'st16', 14, 0),
    (0x13f560, 0x13f53c, 0x13f564, 14, 'st8', 15, 19),
    (0x13f5b8, 0x13f594, 0x13f5bc, 14, 'st8', 15, 19),
    (0x13f620, 0x13f5fc, 0x13f624, 14, 'st8', 15, 19),
    (0x13f668, 0x13f65c, 0x13f66c, 14, 'st8', 10, 19),
)
WORDS.update({0x13e8c0:0x0c044e2d, 0x13e90c:0xdfbf0040, 0x13e4c0:0x27bdffc0, 0x13eff8:0xa6300000,
              0x13eb64:0xa5fe0000, 0x13ec2c:0xa6340000, 0x13ee40:0xa5ee0000,
              0x13f560:0xa1cf0013, 0x13f5b8:0xa1cf0013,
              0x13f620:0xa1cf0013, 0x13f668:0xa1ca0013})
RAM = 'ps2::guest_source_ram()'
NAMESPACE = 'ps2::at1_dialogue_pointer::session()'
GUEST_RAM_INCLUDE = '#include "at1_guest_source_ram.hpp"\n'
INCLUDE = '#include "at1_dialogue_pointer.hpp"\n' + GUEST_RAM_INCLUDE
READ = '    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n'
READ_PREFIX = '    c.r[15].sd[0] = static_cast<std::int32_t>(0x00AE0000u);\n'
READ_SUFFIX = '    c.r[15].d[0] = c.r[15].d[0] & 24576ull;\n'
RECEIPT = 'at1-dialogue-pointer-instrumentation.json'


def elf_binding(path):
    data = plain_path(path).read_bytes()
    if len(data) != 9974324 or sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF SHA-256/size')
    phoff = struct.unpack_from('<I', data, 28)[0]
    if struct.unpack_from('<6I', data, phoff) != (1, 0x1000, 0x100000, 0x100000, 9938616, 12745834):
        raise ValueError('ELF PT_LOAD drift')
    for pc, word in WORDS.items():
        if struct.unpack_from('<I', data, pc-0xff000)[0] != word:
            raise ValueError(f'original instruction drift {pc:08x}')
    return {'sha256': sha(data), 'size': len(data),
            'words': {f'{pc:08X}': f'{w:08X}' for pc, w in WORDS.items()}}


TEXT_INCLUDE = '#include "at1_text_overlay.hpp"\n'
TEXT_SAFE_AREA = '    if (ps2::at1_text::observe(c, 0x001401E0u)) return;\n'
DRAW_FIRST = '    c.r[4].d[0] = c.r[22].d[0] + 0ull;\n'


def original_unit(name, text):
    """Reverse only the reviewed text safe-area edit, then pin the WHOLE unit."""
    raw = text
    if name == 'unit_0010.cpp' and raw.startswith(TEXT_INCLUDE):
        raw = raw[len(TEXT_INCLUDE):]
        anchor = 'L_001401E0:\n' + TEXT_SAFE_AREA + DRAW_FIRST
        if raw.count(anchor) != 1:
            raise ValueError('exact text safe-area seam drift: '+name)
        raw = raw.replace(anchor, 'L_001401E0:\n' + DRAW_FIRST, 1)
    if name not in UNIT_SHA256 or sha(raw.encode()) != UNIT_SHA256[name]:
        raise ValueError('pinned generated unit SHA-256 drift: '+name)
    return raw


def transform_unit(name, text):
    original_unit(name, text)
    if name == 'unit_0010.cpp':
        for pc, first, method in (
            (0x1401e0, DRAW_FIRST, 'before_draw'),
            (0x1401ec, '    c.budget -= 2;\n', 'after_draw'),
        ):
            # Safe-area changes the final rectangle: capture only AFTER it,
            # including on direct-label entry, and BEFORE the original move.
            prefix = f'L_{pc:08X}:\n'
            if pc == 0x1401e0 and text.startswith(TEXT_INCLUDE):
                prefix += TEXT_SAFE_AREA
            anchor = prefix + first
            if text.count(anchor) != 1:
                raise ValueError('exact direct draw seam drift')
            text = text.replace(anchor, prefix+f'    {NAMESPACE}.{method}(c, {RAM});\n'+first, 1)
    else:
        for pc, first in (
            (0x13e8c0, '    c.budget -= 2;\n    { c.r[31].sd[0] = static_cast<std::int32_t>(0x0013E8C8u);'),
            (0x13e90c, '    c.r[31].d[0] = ld64((c.r[29].w[0] + 64u));\n'),
        ):
            label = f'L_{pc:08X}:\n'
            if text.count(label+first)!=1:
                raise ValueError('exact common balloon return drift')
            call=f'    {NAMESPACE}.finish_balloon(c, 0x{pc:08X}u);\n'
            text=text.replace(label+first,label+call+first,1)
        anchor = READ_PREFIX+READ+READ_SUFFIX
        if text.count(anchor) != 1:
            raise ValueError('exact inline pressed-read seam drift')
        replacement = f'    set32(c.r[15], {NAMESPACE}.pressed_read(c, {RAM}, ld32((c.r[15].w[0] - 5584u))));\n'
        text = text.replace(anchor, READ_PREFIX+replacement+READ_SUFFIX, 1)
        for pc, first, slot in (
            (0x13e4c0, '    set32(c.r[29], c.r[29].w[0] - 64u);\n', '0u'),
            (0x13eff8, '    st16((c.r[17].w[0]), static_cast<std::uint16_t>(c.r[16].w[0]));\n', 'c.r[17].w[0]'),
        ):
            anchor = f'L_{pc:08X}:\n'+first
            if text.count(anchor)!=1:
                raise ValueError('exact native lifetime label drift')
            call=f'    {NAMESPACE}.native_lifetime({RAM}, 0x{pc:08X}u, {slot});\n'
            text=text.replace(anchor,f'L_{pc:08X}:\n'+call+first,1)
        for pc, lo, hi, reg, store, value, offset in LIFETIME:
            start, end = text.index(f'L_{lo:08X}:'), text.index(f'L_{hi:08X}:')
            body=text[start:end]
            addr=f'(c.r[{reg}].w[0]'+(f' + {offset}u)' if offset else ')')
            width=8 if store=='st8' else 16
            statement=f'{store}({addr}, static_cast<std::uint{width}_t>(c.r[{value}].w[0]));'
            if body.count(statement)!=1:
                raise ValueError('exact native retire store drift')
            call=f'{NAMESPACE}.native_lifetime({RAM}, 0x{pc:08X}u, c.r[{reg}].w[0]); '
            text=text[:start]+body.replace(statement,call+statement,1)+text[end:]
    return INCLUDE+text


def predecessor(name, current):
    """Recover the text stage only when the complete dialogue transform replays."""
    raw = current.removeprefix(INCLUDE)
    raw = raw.replace(f'    set32(c.r[15], {NAMESPACE}.pressed_read(c, {RAM}, ld32((c.r[15].w[0] - 5584u))));\n', READ)
    raw = re.sub(r'^    '+re.escape(NAMESPACE)+r'\.(?:before_draw|after_draw|finish_balloon|native_lifetime)\([^;\n]+\);\n', '', raw, flags=re.M)
    raw = re.sub(re.escape(NAMESPACE)+r'\.native_lifetime\([^;]+; ', '', raw)
    if transform_unit(name, raw) != current:
        raise ValueError('exact composed dialogue body drift: '+name)
    return raw


def instrument(folder, output, elf):
    folder, output = plain_path(folder), plain_path(output)
    if output.exists() or output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('fresh non-overlapping output required')
    files = read_inputs(folder)
    if RECEIPT in files or any(b'at1_dialogue_pointer' in b for n,b in files.items() if n.endswith('.cpp')):
        raise ValueError('already dialogue-instrumented')
    binding = elf_binding(elf)
    changed = {n: transform_unit(n, files[n].decode()).encode() for n in UNIT_SHA256}
    transformed = dict(files, **changed)
    project = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-dialogue-pointer-output-v2', 'elf': binding,
               'input': {n: sha(b) for n,b in files.items()},
               'output': {n: sha(b) for n,b in transformed.items()},
               'hooks': ['PRE 001401E0', 'PRE 001401EC (original draw returned)', 'READ 0013EBCC',
                         'PRE 0013E4C0 pool reset', 'PRE 0013EFF8 message birth/reuse']+
                        [f'PRE STORE {pc:08X} message retire' for pc,*_ in LIFETIME],
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'module': {n: sha((project/'native'/n).read_bytes()) for n in
                          ('at1_dialogue_pointer.hpp', 'at1_dialogue_pointer.cpp',
                           'at1_guest_source_ram.hpp', 'at1_source_ram_view.hpp')}}
    if files != read_inputs(folder):
        raise ValueError('generated input changed during copy')
    return publish(output, transformed, RECEIPT, receipt)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    args = parser.parse_args()
    result = instrument(args.input, args.output, args.elf)
    print(json.dumps({'hooks': result['hooks'], 'files': len(result['output'])}))
