#!/usr/bin/env python3
"""Bind retail game-data admission and the DVCI file device to installed data."""
from hashlib import sha256
import json
from pathlib import Path
import re
import shutil
import struct

from instrument_fastboot_units import ELF_SHA256, plain_path, read_inputs
from native_sources import DISC_READ_NATIVE_SOURCES, DISC_READ_RUNTIME_ADAPTERS


UNIT = 'unit_00AC.cpp'
UNIT_SHA256 = 'fc754d0ce648a62b8e84dfdefb3ed4dcf136a6901dee5f9043e3ac282cf88d9f'
RPC_UNIT = 'unit_0096.cpp'
RPC_SHA256 = '074389bc24bcd1e4a75da2e6dc1f5534ff09b37d0154929f958361c81b871188'
CATALOG_UNIT = 'unit_00AD.cpp'
CATALOG_SHA256 = '67c4d51c8fd63ba4d5d606e92e131e076002c554ef1c923df27423fa5df181ed'
BOOT_UNIT = 'unit_0000.cpp'
BOOT_SPAN = (0x101A50, 0x101ACC)
BOOT_SHA256 = 'e5d6012d74d8e50a012652ac4e072af52326caca6c19d8cfa066fb68fe7da02a'
RECEIPT = 'at1-movie-file-instrumentation.json'
NATIVE_SOURCES = DISC_READ_NATIVE_SOURCES

TABLE = (
    0x3B3550, 0x3B35C8, 0x3B36E0, 0, 0x3B37F8, 0x3B3970, 0x3B39C8, 0x3B3A60,
    0x3B3A98, 0, 0x3B3C40, 0x3B3D28, 0x3B3D60, 0, 0x3B3D68, 0, 0x3B3658,
    0, 0, 0, 0, 0, 0, 0, 0x3B3EF0,
)

HOOKS = {
    0x3B3550: ('pump', 48),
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

SOURCE_CALLS = {
    0x108DCC: 0x0C040694,  # Game boot invokes medium preparation.
    0x101A58: 0x0C0D6C46, 0x101A68: 0x0C0D6F9E, 0x101A80: 0x0C0406A5, 0x101A9C: 0x0C0D6D86,
    0x3B3BA0: 0x0C0EC604,  # DVCI read is the caller of the CRI request activation.
    0x3B3594: 0x0C0ECD22,  # The device pump's only per-record callback.
    0x102200: 0x0C0E9A56, 0x102204: 0x0000202D,  # CRI init with a null config pointer.
    0x3A6A38: 0x0C0ED2FE, 0x3A6A50: 0x080ED306,
    0x3B49DC: 0x0C0ED0C8, 0x3B4430: 0x0C0D6E1A,
}


def digest(value):
    return sha256(value).hexdigest()


def authenticate_elf(elf):
    if digest(elf) != ELF_SHA256:
        raise ValueError('unsupported retail movie file ELF')
    if struct.unpack_from('<25I', elf, 0x8e90e8 - 0xff000) != TABLE:
        raise ValueError('DVCI callback table drift')
    for pc, instruction in SOURCE_CALLS.items():
        if struct.unpack_from('<I', elf, pc - 0xff000)[0] != instruction:
            raise ValueError(f'game-data source call drift: {pc:08x}')
    for pc, (_, frame) in HOOKS.items():
        if struct.unpack_from('<I', elf, pc - 0xff000)[0] != (0x27bd0000 | (-frame & 0xffff)):
            raise ValueError(f'DVCI entry opcode drift: {pc:08x}')


def label(pc):
    return f'\nL_{pc:08X}:\n'


def span(text, begin, end):
    first, last = label(begin), label(end)
    if text.count(first) != 1 or text.count(last) != 1:
        raise ValueError(f'missing game-data span boundary: {begin:08x}')
    at = text.index(first)
    return text[at:text.index(last, at + len(first))]


def replace_spans(unit, suffix, replacements):
    source = unit.decode()
    retired = set()
    labels = r'^L_([A-F0-9]{8}):$'
    for begin, end, new in replacements:
        old = span(source, begin, end)
        retired.update(set(re.findall(labels, old, re.M)) - set(re.findall(labels, new, re.M)))
        source = source.replace(old, new, 1)
    switch = r'^    case (\d+)u: goto L_([A-F0-9]{8});\n'
    removed = {match[1] for match in re.finditer(switch, source, re.M) if match[2] in retired}
    source = re.sub(switch, lambda match: '' if match[2] in retired else match[0], source, flags=re.M)
    if (retired.intersection(re.findall(r'goto L_([A-F0-9]{8});', source)) or
            removed.intersection(re.findall(rf'\bunit_{suffix}\(c, (\d+)u,', source))):
        raise ValueError(f'live transfer reaches a retired game-data continuation in {suffix}')
    table = re.search(rf'(const std::uint16_t entries_{suffix}\[4096\] = \{{)(.*?)(\n\}};)', source, re.S)
    if not table or not removed.issubset(re.findall(r'\b\d+\b', table[2])):
        raise ValueError(f'game-data dispatch table drift in {suffix}')
    contents = re.sub(r'\b\d+\b', lambda match: '0' if match[0] in removed else match[0], table[2])
    return (source[:table.start(2)] + contents + source[table.end(2):]).encode()


def translate_unit(unit):
    if digest(unit) != UNIT_SHA256:
        raise ValueError('DVCI AOT unit drift')
    owner = 'ps2::at1_movie_file'
    text = unit.decode()

    # The authenticated mount resolves filenames. CRI still schedules the
    # actual decoder request, including the EE worker's lock and CDVDFSV IRQ.
    def entry(pc, name):
        return label(pc) + f'    {owner}::{name}(c); return;\n'

    catalog = (entry(0x3B3658, 'exists') + entry(0x3B36E0, 'size') +
               span(text, 0x3B37D8, 0x3B37F8) + entry(0x3B37F8, 'open_source'))
    result = replace_spans(unit, '00AC', [
        (0x3B3658, 0x3B3970, catalog),
        (0x3B3E08, 0x3B3FB8, entry(0x3B3EF0, 'control')),
    ]).decode()

    def insert(pc, body):
        nonlocal result
        at = label(pc)
        if result.count(at) != 1:
            raise ValueError(f'CRI source label drift at {pc:08x}')
        result = result.replace(at, at + '    ' + body + '\n', 1)

    # Old checkpoints can still own an accepted native read with no guest
    # request record. Keep that handle's native callbacks until it closes.
    for pc, name in ((0x3B3970, 'close'), (0x3B39C8, 'seek'), (0x3B3A60, 'tell'),
                     (0x3B3C40, 'stop'), (0x3B3D28, 'status'), (0x3B3D68, 'completed_bytes')):
        predicate = 'source_current' if name in ('status', 'completed_bytes') else 'source_slot'
        code = f'if (!{owner}::{predicate}(c.r[4].w[0])) {{ {owner}::{name}(c); return; }}'
        if name in ('stop', 'close'):
            code += f'\n    {owner}::cancel_source(c.r[4].w[0]);'
        insert(pc, code)
    insert(0x3B3528, f'{owner}::retire_source(c.r[16].w[0]);')
    insert(0x3B3D00, f'{owner}::retire_source(c.r[16].w[0]);')
    insert(0x3B39A0, f'{owner}::release_source(c.r[16].w[0]);')
    insert(0x3B3A98, f'if (!{owner}::source_read(c)) return;')
    insert(0x3B3550, f'if (!{owner}::service_source(c)) return;')
    probe = span(result, 0x3B3588, 0x3B359C)
    marker = 'static_cast<std::int8_t>(ld8((c.r[16].w[0])))'
    if probe.count(marker) != 1:
        raise ValueError('DVCI source slot dispatcher drift')
    result = result.replace(probe, probe.replace(marker, f'{owner}::source_slot(c.r[16].w[0]) ? {marker} : 0'), 1)


    # Register after all request fields have been written, while the source
    # lock is held. The subsequent worker launch selects the precise token
    # before entering sceCdRead, even when multiple slots share an extent.
    # The only caller preserves its DVCI slot in s0, saved at sp + 0 by
    # 0x3B1810. This identifies the exact file even when a CRI record is reused.
    activation = span(result, 0x3B189C, 0x3B18C8)
    result = result.replace(activation, activation + f'    {owner}::bind_source_request(ld32(c.r[29].w[0]), c.r[17].w[0]);\n', 1)
    return b'#include "at1_movie_file.hpp"\n' + result.encode()


def translate_rpc(unit):
    if digest(unit) != RPC_SHA256:
        raise ValueError('sceCdRead RPC AOT unit drift')
    text = unit.decode()
    # The caller's saved return address identifies the CRI worker. Its saved
    # s1 is the request whose immutable source was bound at activation.
    call = '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x0035B9E8u);'
    if text.count(call) != 1:
        raise ValueError('sceCdRead RPC launch drift')
    select = ('    ps2::at1_movie_file::select_source_request(\n'
              '        ld32(c.r[29].w[0] + 112u) == 0x003B1EE8u ? ld32(c.r[29].w[0] + 32u) : 0u);\n')
    return b'#include "at1_movie_file.hpp"\n' + text.replace(call, select + call).encode()


def translate_boot(unit):
    if digest(span(unit.decode(), *BOOT_SPAN).encode()) != BOOT_SHA256:
        raise ValueError('installed game AOT startup drift')
    result = label(0x101A50) + label(0x101A94) + (
        '    ps2::disc::require_installed_game();\n'
        '    c.r[2].d[0] = 0;\n'
        '    c.pc = c.r[31].w[0];\n'
        '    return;\n')
    return b'#include "ps2/disc.hpp"\n' + replace_spans(unit, '0000', [(*BOOT_SPAN, result)])


def translate_catalog(unit):
    if digest(unit) != CATALOG_SHA256:
        raise ValueError('DVCI AOT catalog loader drift')
    # Retail boot supplies no optional file-list. The DVCI callers now use
    # the installed names directly. The optional initializer reports no list.
    no_catalog = label(0x3B4908) + '    c.r[2].d[0] = 0; c.pc = c.r[31].w[0]; return;\n'
    return replace_spans(unit, '00AD', [(0x3B4320, 0x3B44A8, ''), (0x3B4908, 0x3B4A88, no_catalog)])


def binding_sources(project, runtime=None):
    root = project / 'upstream/runtime' if runtime is None else runtime
    result = {name: digest(plain_path(project / name).read_bytes()) for name in NATIVE_SOURCES}
    result.update({'upstream/runtime/' + name: digest(plain_path(root / name).read_bytes())
                   for name in DISC_READ_RUNTIME_ADAPTERS})
    return result


def instrument(folder, output, elf, *, runtime=None):
    folder, output, elf = map(plain_path, (folder, output, elf))
    if output.exists() or output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('movie file stage requires fresh disjoint output')
    authenticate_elf(elf.read_bytes())
    files = read_inputs(folder)
    if RECEIPT in files:
        raise ValueError('movie file stage already applied')
    result = {**files,
              UNIT: translate_unit(files[UNIT]),
              RPC_UNIT: translate_rpc(files[RPC_UNIT]),
              BOOT_UNIT: translate_boot(files[BOOT_UNIT]),
              CATALOG_UNIT: translate_catalog(files[CATALOG_UNIT])}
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
