"""Retire the source SDK's material/line writers before transport allocation.

This final-stage module uses named native source owners. No register index,
packet envelope, output cursor or capacity-flush branch survives translation.
Uncalled generic SDK authors are removed after the complete ELF caller census.
"""
from __future__ import annotations

import hashlib
import re
import struct

OWNER = 'unit_0003.cpp'
ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
# start, end, native owner (None = retired author), complete AOT SHA256.
SPANS = (
    (0x10de48, 0x10ded4, None, 'dfe5d8eb8e990a79a242242186dc114bc0aff84b754ac61c5e3cc37fd6cb0edd'),
    (0x10ded4, 0x10df5c, None, '059d78ad062dd28d624723ed69a5a8703b15a272bc507af4cf4c1c6144a967c4'),
    (0x10df5c, 0x10e02c, 'texture_alpha', 'd3790c84b9c1cc80acef0c1ab8dc3af4cf16231fb904ec7e16157e8be3d153ae'),
    (0x10e02c, 0x10e0f0, 'fog_color', 'b0934886334b03589040c076e864bb042620cdd5b4a21ca6d5bdd92f15bc41d4'),
    (0x10e0f0, 0x10e194, None, 'd718a47f7f27764f6beb5a1accd5ab327548deff9b9cea47aea89773b14d11b3'),
    (0x10e194, 0x10e264, 'palette_window', '531f6ca6d77b6eb3a0ee58b697a87ac9bb5e7e81636cee166ee4f61dda5173b2'),
    (0x10e264, 0x10e3b4, None, 'f1b55a7ab71875bb07c6cbde140e5218762417ae43e8ba90d8160316c9da27e7'),
    (0x10e490, 0x10e5ec, 'clamp', '9b95b0a3ed9bd7ad3d4ac1d484bb70d91f0a13416d7c4de8146e6f35ddd964ac'),
    (0x10e5ec, 0x10e6b8, 'filter', '50aee0662e048ee7f5b8b7f9f7ed5f48dd5c99cdb8155e2b6eebb6790542ac99'),
    (0x10e6b8, 0x10e79c, 'blend', '9a5eded765be97928f5e943edfc47b747e82aa820e166686977e58c4d8625288'),
    (0x10e79c, 0x10e8f8, 'test_depth', 'd220289cbdd250b08d5932e3dd7920f0d09d398e1137c5a63a06a839a5d195fa'),
    (0x10e8f8, 0x10e9d0, 'depth_write', 'f5b5be8fc581684b7cf11b64ae58f4d2422152047579c66dd66b4cb782537690'),
    (0x10e9d0, 0x10eb08, 'scissor', '967c93b79d31e00f8acd420f65ae31df49b568ca115a9e38e12b830b1e2761cf'),
    (0x10eb08, 0x10eba8, None, 'c0e6528074e1874db88968f6e22cb566156d8528b43ec9df7d00d06bfbef32a7'),
    (0x10eba8, 0x10ec34, None, '21e0df4766e1667b1b45f46d96a0b43f8dfa1411d850e2dcc89ebe5d0e41c0f5'),
    (0x10ed5c, 0x10ee70, None, '60a3ac13de7450a921de8bb5f40d868c79225667aed0ddf8e0e0774a1ef99994'),
    (0x10ee70, 0x10efac, 'line', 'b0681ca60f353a44be6fa6bbab80fa8e85f2295707dd4df79e15bcf3b8da08c5'),
    (0x10efac, 0x10f0e8, None, '767d797db13bc46474f1f99e3acd917f629fd674c588f1535d4bdeb68547e2fa'),
)
DATA = ((0x94b1e0, 0x94b2e0),)
# The image/glyph/movie owners already removed five cache invalidations; the
# source backdrop stage removes the last three. No callable no-op survives.
RETIRED_BARRIER_CALLERS = (0x10cd30, 0x10cea8, 0x1319a8, 0x131a30,
                           0x1346f4, 0x134754, 0x134854, 0x14d51c)


def block(text, first, last):
    start, end = f'L_{first:08X}:\n', f'L_{last:08X}:\n'
    if text.count(start) != 1 or text.count(end) != 1 or text.index(start) >= text.index(end):
        raise ValueError('native screen material source boundaries changed')
    return text[text.index(start):text.index(end)]


def validate_elf(elf):
    if len(elf) != 9974324 or hashlib.sha256(elf).hexdigest() != ELF_SHA256:
        raise ValueError('native screen material requires the pinned retail ELF')
    # No J/JAL or literal source pointer reaches an obsolete generic author.
    # Both instruction and data sections participate; aliases cannot retain
    # another SDK route. The runtime has no interpreter fallback at its labels.
    dead = {first for first, _, owner, _ in SPANS if owner is None and first != 0x10de48}
    jumps = {(opcode << 26) | (first >> 2) for first in dead for opcode in (2, 3)}
    pointers = {first | alias for first in dead for alias in (0, 0x20000000, 0x30000000, 0x80000000, 0xa0000000)}
    for (value,) in struct.iter_unpack('<I', elf[:len(elf)//4*4]):
        if value in jumps or value in pointers:
            raise ValueError('retired screen SDK author acquired a caller')
    callers = []
    constants = {}
    for offset, (word,) in enumerate(struct.iter_unpack('<I', elf[0x1000:0x1000+0x2df560])):
        pc = 0x100000+offset*4
        op, rs, rt = word >> 26, (word >> 21) & 31, (word >> 16) & 31
        if op in (2, 3) and 0x10de48 <= (word & 0x3ffffff)*4 < 0x10ded4:
            if (word & 0x3ffffff)*4 != 0x10de48:
                raise ValueError('retired texture barrier acquired an interior caller')
            callers.append(pc)
        value = None
        if op == 15:
            constants[rt] = (word & 65535) << 16
        elif op in (9, 25, 13) and rs in constants:
            low = word & 65535
            value = (constants[rs] | low) if op == 13 else (constants[rs]+(low if low < 32768 else low-65536)) & 0xffffffff
            constants[rt] = value
        elif op not in (2, 3, 4, 5, 6, 7, 40, 41, 43, 44, 45, 46, 47, 55, 63):
            constants.pop((word >> 11) & 31 if op == 0 else rt, None)
        if value is not None and 0x10de48 <= value & 0x1fffffff < 0x10ded4:
            raise ValueError('retired texture barrier acquired an indirect caller')
        if op in (2, 3, 4, 5, 6, 7) or (op == 0 and word & 63 in (8, 9)):
            constants.clear()
    if tuple(callers) != RETIRED_BARRIER_CALLERS:
        raise ValueError('retired texture barrier source caller set changed')
    for first, last in ((0x3e6d30, 0x8fbc68), (0x8fc100, 0xa76a30), (0xa76b80, 0xa7a6b8)):
        for (word,) in struct.iter_unpack('<I', elf[first-0xff000:last-0xff000]):
            if 0x10de48 <= word & 0x1fffffff < 0x10ded4:
                raise ValueError('retired texture barrier acquired a data pointer')


def validate(text, elf):
    validate_elf(elf)
    if 'screen_material_source::' in text:
        raise ValueError('native screen material already instrumented')
    for first, last, _, expected in SPANS:
        if hashlib.sha256(block(text, first, last).encode()).hexdigest() != expected:
            raise ValueError(f'native screen complete material author changed: {first:#x}')


def prefix(elf):
    guards = [(first, last, False) for first, last, owner, _ in SPANS if owner is not None]
    guards += [(first, last, True) for first, last in DATA]
    lines = ['#include "at1_screen_material_source.hpp"', 'namespace {']
    for index, (first, last, _) in enumerate(guards):
        data = elf[first-0xff000:last-0xff000]
        lines += [f'constexpr std::uint8_t at1_screen_material_guard_{index}[]={{' +
                  ','.join(str(byte) for byte in data) + '};']
    lines += ['constexpr ps2::screen_material_source::Guard at1_screen_material_guards[]={']
    for index, (first, _, data) in enumerate(guards):
        lines += [f'{{0x{first:x}u,at1_screen_material_guard_{index},{str(data).lower()}}},']
    lines += ['};', 'constexpr ps2::screen_material_source::Binding at1_screen_material_binding{at1_screen_material_guards};', '}']
    return '\n'.join(lines)+'\n'


def instrument_unit(name, text, elf):
    if name != OWNER:
        return text
    validate(text, elf)
    for first, last, owner, _ in SPANS:
        old = block(text, first, last)
        labels = re.findall(r'^(L_[0-9A-F]{8}):$', old, re.M)
        replacement = labels[0]+':\n'
        if owner is not None:
            replacement += f'    ps2::screen_material_source::{owner}(c,at1_screen_material_binding);\n    return;\n'
        replacement += ''.join(label+':\n' for label in labels[1:])
        replacement += '    ps2::screen_material_source::retired_continuation();\n'
        text = text.replace(old, replacement, 1)
    return prefix(elf)+text
