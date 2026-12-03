#!/usr/bin/env python3
"""Bind the retail DVCI file device to installed SFD handles."""
from hashlib import sha256
import json
from pathlib import Path
import shutil
import struct

from instrument_fastboot_units import ELF_SHA256, plain_path, read_inputs


UNIT = 'unit_00AC.cpp'
UNIT_SHA256 = 'fc754d0ce648a62b8e84dfdefb3ed4dcf136a6901dee5f9043e3ac282cf88d9f'
RECEIPT = 'at1-movie-file-instrumentation.json'
NATIVE_SOURCES = tuple('native/at1_movie_file' + suffix for suffix in ('.cpp', '.hpp'))
ADAPTER_SOURCES = ('runtime/src/disc.cpp', 'runtime/include/ps2/disc.hpp')

TABLE = (
    0x3B3550, 0x3B35C8, 0x3B36E0, 0, 0x3B37F8, 0x3B3970, 0x3B39C8, 0x3B3A60,
    0x3B3A98, 0, 0x3B3C40, 0x3B3D28, 0x3B3D60, 0, 0x3B3D68, 0, 0x3B3658,
    0, 0, 0, 0, 0, 0, 0, 0x3B3EF0,
)

HOOKS = {
    0x3B3488: ('pump', 16),
    0x3B3658: ('exists', 80),
    0x3B36E0: ('size', 80),
    0x3B37F8: ('open', 48),
    0x3B3970: ('close', 16),
    0x3B39C8: ('seek', 16),
    0x3B3A60: ('tell', 16),
    0x3B3A98: ('read', 48),
    0x3B3C40: ('stop', 48),
    0x3B3D28: ('status', 16),
    0x3B3D68: ('completed_bytes', 16),
    0x3B3EF0: ('control', 16),
}


def digest(value):
    return sha256(value).hexdigest()


def authenticate_elf(elf):
    if digest(elf) != ELF_SHA256:
        raise ValueError('unsupported retail movie file ELF')
    if struct.unpack_from('<25I', elf, 0x8e90e8 - 0xff000) != TABLE:
        raise ValueError('DVCI callback table drift')
    for pc, (_, frame) in HOOKS.items():
        if struct.unpack_from('<I', elf, pc - 0xff000)[0] != (0x27bd0000 | (-frame & 0xffff)):
            raise ValueError(f'DVCI entry opcode drift: {pc:08x}')


def translate_unit(unit):
    if digest(unit) != UNIT_SHA256:
        raise ValueError('DVCI AOT unit drift')
    for pc, (name, frame) in HOOKS.items():
        anchor = f'\nL_{pc:08X}:\n'
        start = anchor + f'    set32(c.r[29], c.r[29].w[0] - {frame}u);\n'
        if unit.count(start.encode()) != 1:
            raise ValueError(f'DVCI entry shape drift: {pc:08x}')
        line = f'    if (ps2::at1_movie_file::{name}(c)) return;\n'
        unit = unit.replace(start.encode(), (anchor + line + start[len(anchor):]).encode(), 1)
    return b'#include "at1_movie_file.hpp"\n' + unit


def binding_sources(project, runtime=None):
    root = project / 'upstream/runtime' if runtime is None else runtime
    result = {name: digest(plain_path(project / name).read_bytes()) for name in NATIVE_SOURCES}
    result.update({'upstream/runtime/' + name: digest(plain_path(root / name).read_bytes())
                   for name in ADAPTER_SOURCES})
    return result


def instrument(folder, output, elf, *, runtime=None):
    folder, output, elf = map(plain_path, (folder, output, elf))
    if output.exists() or output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('movie file stage requires fresh disjoint output')
    authenticate_elf(elf.read_bytes())
    files = read_inputs(folder)
    if RECEIPT in files:
        raise ValueError('movie file stage already applied')
    result = {**files, UNIT: translate_unit(files[UNIT])}
    record = {
        'format': 'at1-movie-file-aot-output-v1',
        'input': {'elf_sha256': ELF_SHA256, 'files': {name: digest(data) for name, data in files.items()}},
        'instrumenter_sha256': digest(Path(__file__).read_bytes()),
        'module_sources': binding_sources(Path(__file__).resolve().parents[1], runtime),
        'files': {name: digest(data) for name, data in result.items()},
    }
    if read_inputs(folder) != files:
        raise ValueError('movie file stage input changed during translation')
    output.mkdir(parents=True)
    try:
        for name, data in result.items():
            with (output / name).open('xb') as stream:
                stream.write(data)
        with (output / RECEIPT).open('x') as stream:
            json.dump(record, stream, indent=2)
            stream.write('\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return record
