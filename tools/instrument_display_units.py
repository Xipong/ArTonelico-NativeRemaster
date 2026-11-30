"""Retire the complete source display-bank publisher before graphics transport.

Composed by the resource stage, after the menu SDK hooks. All source dimensions,
bank selection and clear policy are authenticated at their original authors.
Only the old display/GIF SDK publisher disappears; source CPU effects are owned
by at1_display_source. No input folder or retail data is modified.
"""
from __future__ import annotations

import hashlib
import re
import struct

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
OWNER = 'unit_008F.cpp'
TEXTURE_OWNER = 'unit_0003.cpp'
SPANS = (
    (TEXTURE_OWNER, 0x10d1ec, 0x10d3b4,
     'afa41ffac1a53684fabf4cfcddc9de8652a03fc83a1fa55727cceeb890213f63',
     'd8ec432eb3ba932f01b42878119b111b9dc33f3791e6f1862bb296a95277cc4c'),
    ('unit_0001.cpp', 0x106320, 0x10694c,
     '3de85e33413cdc2a94fcf385e2e7ff75ed0c64794d0a01024965dfdc593388a0',
     'c3b3363842aadca48edd001c19ea491b1e82022f4870d2ee97652d953ab28899'),
    ('unit_0020.cpp', 0x183cfc, 0x183d30,
     '565444cdbe72b5024de5060d12042bdb40839921825554222ef0ccd07a2124ab',
     'c43a2973752e5b182201866166225733dcaea1a00eb23b70603dbb7587388d96'),
    (OWNER, 0x33cff0, 0x33d190,
     '23cb09e3cdab83838b22860228be1071e5796ff04c5d3eaac6c70a4056e3a18b',
     '0caf01f5c3e40af2b05b2c5f8e2e098f59c76e3d842ed1e01f4d2ede39797aa2'),
    (OWNER, 0x33d2a8, 0x33d9d0,
     'a9ca5fe9e8c705849790bbd7d6025cfe2ff64a5380ad40563ffd4687d0046984',
     'ce7b7a08bcaff878ff231531b8ef7067bd827d4d75e1654c5edb858c354cf2a5'),
    (OWNER, 0x33ec78, 0x33f350,
     'e6d9f12db3999a74d9519e7f0f81c560325b672dfcf7442b08912fb0d30ddda2',
     '3803e65db2b9471cd5c7b212f8716579ba70a656eb774714f15f1e8324031409'),
)
PUBLISHER = (0x33ef60, 0x33efc0,
             '8daacb60ab19744a54bf4e3f60989374667d9796fb02f7354b58fba9896eef2d')
CALLERS = (0x1067cc, 0x1067d8, 0x1068b4)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def block(source, begin, end):
    a, b = f'L_{begin:08X}:\n', f'L_{end:08X}:\n'
    if source.count(a) != 1 or source.count(b) != 1 or source.index(a) >= source.index(b):
        raise ValueError('native display source boundaries changed')
    return source[source.index(a):source.index(b)]


def validate_elf(data):
    if len(data) != 9974324 or sha(data) != ELF_SHA256:
        raise ValueError('native display requires the pinned retail ELF')
    for _, first, last, _, expected in SPANS:
        if sha(data[first-0xff000:last-0xff000]) != expected:
            raise ValueError('native display original instruction span changed')
    # The publisher has exactly these original JALs and no literal function
    # pointers, including cached/uncached aliases. Entry still rejects an
    # unknown computed caller rather than retaining a hidden legacy route.
    calls = tuple(i+0xff000 for i in range(0x1000, len(data)-3, 4)
                  if struct.unpack_from('<I', data, i)[0] == 0x0c000000 | (0x33ef60 >> 2))
    if calls != CALLERS:
        raise ValueError('native display publisher caller census changed')
    for address in (0x33ef60, 0x2033ef60, 0x3033ef60, 0x8033ef60, 0xa033ef60):
        needle = struct.pack('<I', address)
        if any(data[i:i+4] == needle for i in range(0, len(data)-3, 4)):
            raise ValueError('native display publisher has an indirect pointer owner')


def validate(files, data):
    validate_elf(data)
    for name, first, last, expected, _ in SPANS:
        source = files[name].decode() if isinstance(files[name], bytes) else files[name]
        if 'at1_display_source::publish' in source:
            raise ValueError('native display already instrumented')
        body = block(source, first, last)
        # A standalone behavioral fixture may also consume the complete final
        # label stage. Its two exact, independent scratch-retirement hooks have
        # no bearing on the source display values and stay in the output.
        if name == 'unit_0001.cpp':
            for pc in (0x106320, 0x1068c0):
                anchor = f'L_{pc:08X}:\n'
                body = body.replace(anchor + '    at1::native_packets::discard_pending();\n', anchor, 1)
        if sha(body.encode()) != expected:
            raise ValueError(f'native display complete author changed at {first:08X}')
    owner = files[OWNER].decode() if isinstance(files[OWNER], bytes) else files[OWNER]
    entries = re.search(r'const std::uint16_t entries_008F\[4096\] = \{(.*?)\n\};', owner, re.S)
    table = [int(value) for value in re.findall(r'\d+', entries[1])] if entries else []
    for pc, entry in ((0x33ef60, 207), (0x33ef88, 208), (0x33ef98, 209), (0x33efa8, 210)):
        if owner.count(f'case {entry}u: goto L_{pc:08X};') != 1:
            raise ValueError('native display source dispatcher changed')
        if len(table) != 4096 or table[(pc-0x33c000)//4] != entry:
            raise ValueError('native display source entry table changed')


def prefix(data):
    validate_elf(data)
    lines = ['#include "at1_display_source.hpp"', 'namespace {']
    for i, (name, first, last, _, _) in enumerate(SPANS):
        if name == TEXTURE_OWNER:
            continue  # separate cold proof for the per-frame texture author
        raw = data[first-0xff000:last-0xff000]
        lines.append('constexpr std::uint8_t at1_display_guard_' + str(i) + '[]={' +
                     ','.join(str(byte) for byte in raw) + '};')
    lines.append('constexpr ps2::at1_display_source::Guard at1_display_guards[]={')
    for i, (name, first, _, _, _) in enumerate(SPANS):
        if name == TEXTURE_OWNER:
            continue
        lines.append(f'{{0x{first:x}u,at1_display_guard_{i}}},')
    lines += ['};', 'constexpr ps2::at1_display_source::Binding at1_display_binding{at1_display_guards};', '}']
    return '\n'.join(lines) + '\n'


def instrument_unit(source, data):
    if 'at1_display_source' in source:
        raise ValueError('native display already instrumented')
    first, last, expected = PUBLISHER
    original = block(source, first, last)
    if sha(original.encode()) != expected:
        raise ValueError('native display complete publisher changed')
    owned = ('L_0033EF60:\n'
             '    ps2::at1_display_source::publish(c,at1_display_binding);\n'
             '    return;\n')
    for label in re.findall(r'^(L_[0-9A-F]{8}):$', original, re.M)[1:]:
        owned += label + ':\n'
    owned += '    ps2::at1_display_source::retired_continuation();\n'
    return prefix(data) + source.replace(original, owned, 1)


def instrument_texture_descriptors(source):
    _, first, last, expected, _ = SPANS[0]
    original = block(source, first, last)
    if sha(original.encode()) != expected:
        raise ValueError('native display texture descriptor author changed')
    anchor = 'L_0010D21C:\n'
    if original.count(anchor) != 1:
        raise ValueError('native display texture descriptor selection changed')
    return '#include "at1_display_source.hpp"\n' + source.replace(
        anchor, anchor + '    ps2::at1_display_source::bind_texture_descriptor(c);\n', 1)
