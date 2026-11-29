#!/usr/bin/env python3
"""Bind the retail 1x ENDING20 producer on the exact fastboot+widescreen unit."""
import argparse
from hashlib import sha256
import json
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
# Before first original IMAGE submission; after first actual sprite authoring;
# after final DMA and GIF-path synchronization, before original cleanup.
SITES = {0x14D514: ('arm', 0x0C04D46B), 0x14D554: ('ready', 0x0C041A53),
         0x14D598: ('finish', 0x0C060B84)}


def _slots(text):
    for pc, (hook, _) in SITES.items():
        anchor = f'\nL_{pc:08X}:\n'
        if text.count(anchor) != 1:
            raise ValueError(f'FMV source slot drift: {pc:08X}')
        text = text.replace(anchor, anchor + f'    ps2::gs::at1_fmv::{hook}(c);\n', 1)
    call = '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x0014D51Cu);'
    begin = text.index(call)
    end = text.index('\n', begin)
    instruction = text[begin:end]
    leaf = 'unit_000D(c, 131u, depth + 1u);'
    if instruction.count(leaf) != 1:
        raise ValueError('FMV CT32 SDK call drift')
    instruction = instruction.replace(leaf, '{ ps2::gs::at1_fmv::RollDmaScope source(c); ' + leaf + ' }')
    return text[:begin] + instruction + text[end:]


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
