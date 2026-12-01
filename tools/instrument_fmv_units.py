#!/usr/bin/env python3
"""Replace the retail movie upload author with owned native image publications."""
import argparse
from hashlib import sha256
import json
import re
from pathlib import Path
import shutil
from struct import unpack_from

import instrument_widescreen_units as wide

UNIT = 'unit_0013.cpp'
UNIT_SHA256 = '793cd929ef03f316d8622248045afe0a0c3c2207938d8ccceaf859ec432820e2'
ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_SIZE = 9974324
INCLUDE = '#include "at1_fmv_hooks.hpp"\n'
RECEIPT_NAME = 'at1-fmv-instrumentation.json'
# These are source-owner boundaries, independent of the movie table/record.
SITES = {0x14CD44: ('require_native_source', 0xAF8F8FEC),
         0x14D480: ('initialize_native_descriptor', 0x03C0202D),
         0x14D4B0: ('begin_native', 0x0000882D),
         0x14D548: ('bind_native_column', 0x0280202D),
         0x14D598: ('end_native', 0x0C060B84)}


def _body(text,begin,end):
    first,last=f'\nL_{begin:08X}:\n',f'\nL_{end:08X}:\n'
    if text.count(first)!=1 or text.count(last)!=1:
        raise ValueError('FMV source body drift')
    return text[text.index(first):text.index(last)]


def _retired(block,keep=()):
    labels=re.findall(r'^L_([0-9A-F]{8}):$',block,re.M)
    retired=''.join(f'\nL_{pc}:\n' for pc in labels if int(pc,16) not in keep)
    return retired+'    throw std::runtime_error("Retired movie graphics continuation");\n' if retired else ''


def _slots(text):
    # The complete predecessor is authenticated before this function. Delete
    # the original IMAGE chain generator and the entire per-column transfer
    # block. Keep source geometry, CPU bookkeeping and the ordered sprite send.
    # Decoder/audio allocation and callbacks keep their original ordering.
    # Only the no-longer-consumed per-column IMAGE buffers and their matching
    # frees disappear; all object completion fields still run at CDD8.
    # Every preceding draw is already queued with its immutable resources;
    # the begin/column drains have no CPU, decoder or audio side effects.
    for lo,hi in ((0x14d458,0x14d460),(0x14d554,0x14d55c)):
        old=_body(text,lo,hi)
        text=text.replace(old,f'\nL_{lo:08X}:\n    c.budget -= 2;\n    goto L_{hi:08X};\n'+_retired(old,(lo,)),1)
    old=_body(text,0x14cd44,0x14cdd8)
    cut=old.index('    c.r[18].d[0] = 0ull + 0ull;')
    prefix=old[:cut].replace('L_0014CD44:\n',
        'L_0014CD44:\n    ps2::renderer::at1_fmv::require_native_source();\n',1)
    text=text.replace(old,prefix+'    c.budget -= 8;\n    goto L_0014CDD8;\n'+_retired(old[cut:]),1)
    old=_body(text,0x14cf78,0x14cfc8)
    cut=old.index('    set32(c.r[15], ld32((c.r[17].w[0] + 212u)));')
    text=text.replace(old,'\nL_0014CF78:\n'
        '    st32((c.r[28].w[0] - 28692u), 0u);\n'
        '    c.budget -= 1;\n'+old[cut:]+'    goto L_0014CFC8;\n'+_retired(old[:cut],(0x14cf78,)),1)
    old=_body(text,0x14d078,0x14d230)
    text=text.replace(old,_retired(old),1)
    old=_body(text,0x14d4c4,0x14d524)
    text=text.replace(old,'\nL_0014D4C4:\n'
        '    goto L_0014D524;\n'+_retired(old,(0x14d4c4,)),1)
    old=_body(text,0x14d460,0x14d480)
    text=text.replace(old,'\nL_0014D460:\n    goto L_0014D480;\n'+_retired(old,(0x14d460,)),1)
    old=_body(text,0x14d480,0x14d4b0)
    text=text.replace(old,'\nL_0014D480:\n'
        '    ps2::renderer::at1_fmv::initialize_native_descriptor(c);\n'
        '    goto L_0014D4B0;\n'+_retired(old,(0x14d480,)),1)
    old=_body(text,0x14d598,0x14d5a0)
    text=text.replace(old,'\nL_0014D598:\n'
        '    goto L_0014D5A0;\n'+_retired(old,(0x14d598,)),1)
    old=_body(text,0x14d560,0x14d598)
    cut=old.index('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00AE0000u);')
    text=text.replace(old,old[:cut]+'    goto L_0014D598;\n'+_retired(old[cut:]),1)
    for pc,hook in ((0x14d4b0,'begin_native'),(0x14d548,'bind_native_column'),(0x14d598,'end_native')):
        anchor=f'\nL_{pc:08X}:\n'
        if text.count(anchor)!=1:raise ValueError(f'FMV source slot drift: {pc:08X}')
        text=text.replace(anchor,anchor+f'    ps2::renderer::at1_fmv::{hook}(c);\n',1)
    return text


def elf_binding(elf):
    digest = sha256(elf).hexdigest()
    if len(elf) != ELF_SIZE or digest != ELF_SHA256:
        raise ValueError('unsupported retail FMV ELF SHA-256/size')
    phoff = unpack_from('<I', elf, 28)[0]
    if unpack_from('<6I', elf, phoff) != (1, 0x1000, 0x100000, 0x100000, 9938616, 12745834):
        raise ValueError('FMV ELF PT_LOAD mapping drift')
    for pc, (_, word) in SITES.items():
        if unpack_from('<I', elf, pc - 0xff000)[0] != word:
            raise ValueError(f'FMV slot opcode drift: {pc:08X}')
    return {'sha256': digest, 'size': len(elf),
            'words': {f'{pc:08X}': f'{word:08X}' for pc, (_, word) in SITES.items()}}


def _authenticate_source(text, *, production):
    # Undo only the reviewed changes, check the complete fastboot/raw pin in
    # wide.composition_original, then require exact byte-for-byte forward replay.
    try:
        previous = wide.composition_original(UNIT, text)
        if not production and text == previous:
            return
        if not production or sha256(previous.encode()).hexdigest() == wide.FASTBOOT_0013_SHA256:
            label, first = wide.MOVIE_ANCHOR.splitlines(keepends=True)
            with_movie = previous.replace(wide.MOVIE_ANCHOR, label + wide.MOVIE_CALL + first, 1)
            if text == wide.INCLUDE + wide.model_visibility_stage(with_movie):
                return
    except ValueError as error:
        raise ValueError('FMV fastboot+widescreen composition drift: ' + UNIT) from error
    raise ValueError('FMV fastboot+widescreen composition drift: ' + UNIT)


def transform_unit(source: bytes, elf: bytes) -> bytes:
    """Single-unit fixture API also supports exact raw/widescreen-only replay."""
    elf_binding(elf)
    text = source.decode('utf-8', errors='strict')
    _authenticate_source(text, production=False)
    return (INCLUDE + _slots(text)).encode()


def _compose(files, elf):
    retail = elf_binding(elf)
    source = files.get(UNIT, b'').decode('utf-8', errors='strict')
    _authenticate_source(source, production=True)
    if RECEIPT_NAME in files or any(
            any(marker in data for marker in (b'at1_fmv::', b'at1_fmv_hooks.hpp'))
            for name, data in files.items() if name.endswith(('.cpp', '.hpp'))):
        raise ValueError('FMV input already contains producer hooks/receipt')
    transformed = (INCLUDE + _slots(source)).encode()
    hooks = {f'{pc:08X}': {'unit': UNIT, 'label': f'L_{pc:08X}', 'hook': hook}
             for pc, (hook, _) in SITES.items()}
    return ({'format': 'at1-fmv-unit-input-v1', 'elf': retail, 'hooks': hooks,
             'files': {name: sha256(data).hexdigest() for name, data in files.items()}}, transformed)


def snapshot(folder, elf):
    return _compose(wide.read_inputs(folder), wide.plain_path(elf).read_bytes())[0]


def instrument(folder, output, elf, binding):
    folder, output = (wide.plain_path(path).resolve() for path in (folder, output))
    if output.exists() or output.is_relative_to(folder) or folder.is_relative_to(output):
        raise ValueError('FMV output must be a fresh, non-overlapping directory')
    elf = wide.plain_path(elf)
    files = wide.read_inputs(folder)
    data = elf.read_bytes()
    actual, unit = _compose(files, data)
    if actual != binding:
        raise ValueError('FMV source/generated input hash binding drift')
    transformed = {**files, UNIT: unit}
    receipt = {'format': 'at1-fmv-unit-output-v1', 'input': actual,
               'instrumenter_sha256': sha256(Path(__file__).read_bytes()).hexdigest(),
               'files': {name: sha256(body).hexdigest() for name, body in transformed.items()}}
    if files != wide.read_inputs(folder) or data != elf.read_bytes():
        raise ValueError('FMV input changed during bound copy')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()
    try:
        for name, body in transformed.items():
            with (output / name).open('xb') as stream:
                stream.write(body)
        with (output / RECEIPT_NAME).open('x', encoding='utf-8') as stream:
            json.dump(receipt, stream, indent=2)
            stream.write('\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=('snapshot', 'apply'))
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--binding', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    binding = wide.plain_path(args.binding)
    if args.operation == 'snapshot':
        if binding.resolve().is_relative_to(wide.plain_path(args.input).resolve()):
            parser.error('binding must be outside input')
        result = snapshot(args.input, args.elf)
        with binding.open('x', encoding='utf-8') as stream:
            json.dump(result, stream, indent=2)
            stream.write('\n')
    else:
        if args.output is None:
            parser.error('apply requires --output')
        instrument(args.input, args.output, args.elf, wide.load_binding(binding))


if __name__ == '__main__':
    main()
