#!/usr/bin/env python3
"""Metadata-only witness for the retail title background's 32-row texture strips.

Execute only the descriptor-initialization instruction span in the exact known
ELF.  This is not a game runner: DMA, image pixels, and inherited GS state are not
emulated.  No executable bytes or game artwork are written to the report.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_SIZE = 9974324
DESCRIPTORS = 0xC3EE40
GLOBALS = 0xC3EE20
MATERIAL = 0xADEC20
BEGIN, END = 0x133F4C, 0x134024
SPANS = {
    'strip_texture_allocation': (0x133B5C, 0x133BBC),
    'title_draw': (0x2D3504, 0x2D36E4),
    'title_background': (0x2D3464, 0x2D3504),
    'background_dispatch': (0x134C34, 0x134D30),
    'background_strip_draw': (0x1345E8, 0x134A38),
    'strip_upload_setup': (0x133D20, 0x133E94),
    'strip_material_and_descriptors': (0x133E94, 0x134040),
    'texture_dimensions': (0x109F70, 0x10A064),
    'sprite_packet': (0x111844, 0x111A0C),
    'upload_packet': (0x134D6C, 0x1351AC),
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def signed32(value):
    value &= 0xFFFFFFFF
    return value if value < 0x80000000 else value - 0x100000000


class Source:
    def __init__(self, data):
        require(len(data) == ELF_SIZE and hashlib.sha256(data).hexdigest() == ELF_SHA256,
                'requires exact SLPS-25604 retail ELF')
        phoff = struct.unpack_from('<I', data, 28)[0]
        require(struct.unpack_from('<6I', data, phoff) ==
                (1, 0x1000, 0x100000, 0x100000, 9938616, 12745834),
                'retail PT_LOAD mapping mismatch')
        self.data = data

    def read(self, pc, count):
        require(0x100000 <= pc and pc + count <= 0x100000 + 9938616,
                'source read outside the pinned file-backed PT_LOAD')
        return self.data[pc - 0xFF000:pc - 0xFF000 + count]

    def word(self, pc):
        return struct.unpack('<I', self.read(pc, 4))[0]

    def calls(self, begin, end):
        return [(pc, (self.word(pc) & 0x03FFFFFF) << 2)
                for pc in range(begin, end, 4) if self.word(pc) >> 26 == 3]

    def expect_i(self, pc, opcode, rs, rt, immediate):
        require(self.word(pc) == (opcode << 26 | rs << 21 | rt << 16 | (immediate & 65535)),
                f'known initializer instruction mismatch at {pc:#x}')


def descriptors(source, offset=(0, 0)):
    """Execute actual instructions, trapping every unselected opcode or memory access."""
    registers, memory, lo = [0] * 32, {}, 0
    registers[16] = MATERIAL
    memory[GLOBALS + 20], memory[GLOBALS + 24] = offset
    pc, pending, count = BEGIN, None, 0
    while pc != END:
        require(BEGIN <= pc < END and count < 2000, 'descriptor control flow escaped its slice')
        word = source.word(pc)
        op, rs, rt, rd = word >> 26, word >> 21 & 31, word >> 16 & 31, word >> 11 & 31
        imm = word & 65535
        simm = imm if imm < 32768 else imm - 65536
        old_pending, pending = pending, None
        if op == 0:
            fn = word & 63
            if fn == 0:  # SLL
                registers[rd] = registers[rt] << (word >> 6 & 31)
            elif fn in (0x21, 0x2D):  # ADDU / DADDU (only small addresses/zero here)
                registers[rd] = registers[rs] + registers[rt]
            elif fn == 0x18:  # MULT
                lo = signed32(registers[rs]) * signed32(registers[rt]) & 0xFFFFFFFF
                registers[rd] = lo  # EE's MULT also writes the encoded destination.
            elif fn == 0x12:  # MFLO
                registers[rd] = lo
            else:
                raise ValueError(f'unselected SPECIAL operation at {pc:#x}')
        elif op == 0x0F:  # LUI
            registers[rt] = imm << 16
        elif op == 0x09:  # ADDIU
            registers[rt] = registers[rs] + simm
        elif op == 0x0A:  # SLTI
            registers[rt] = int(signed32(registers[rs]) < simm)
        elif op == 0x23:  # LW
            address = (registers[rs] + simm) & 0xFFFFFFFF
            require(address in (GLOBALS + 20, GLOBALS + 24), 'unexpected descriptor input read')
            registers[rt] = memory[address]
        elif op == 0x2B:  # SW
            address = (registers[rs] + simm) & 0xFFFFFFFF
            require((DESCRIPTORS <= address < DESCRIPTORS + 14 * 96) or
                    address in range(MATERIAL + 84, MATERIAL + 104, 4),
                    f'descriptor output escaped its destinations at {pc:#x}: {address:#x}')
            memory[address] = registers[rt] & 0xFFFFFFFF
        elif op == 5:  # BNE, including its mandatory delay-slot store
            require(old_pending is None, 'branch in a branch delay slot')
            if registers[rs] != registers[rt]:
                pending = pc + 4 + simm * 4
        else:
            raise ValueError(f'unselected opcode at {pc:#x}')
        registers = [value & 0xFFFFFFFF for value in registers]
        registers[0] = 0
        pc = old_pending if old_pending is not None else pc + 4
        count += 1
    rows = []
    for index in range(14):
        base = DESCRIPTORS + 96 * index
        def pair(offset):
            return [memory[base + offset], memory[base + offset + 4]]
        xy0, xy1 = pair(32), pair(64)
        rows.append({'index': index, 'descriptor': f'0x{base:08X}',
                     'xy0_12_4': xy0, 'xy1_12_4': xy1,
                     'uv0_12_4': pair(16), 'uv1_12_4': pair(48),
                     'logical_rect': [xy0[0] / 16 - 1728, xy0[1] / 16 - 1824,
                                      (xy1[0] - xy0[0]) / 16, (xy1[1] - xy0[1]) / 16],
                     'material_slot': memory[base + 80]})
    return rows, count


def inspect(data):
    source = Source(data)
    # These are the real PSM, width and height arguments in 0x133E94.
    source.expect_i(0x133EC0, 9, 0, 15, 1)
    source.expect_i(0x133EC4, 0x29, 16, 15, 8)
    source.expect_i(0x133ED4, 9, 0, 5, 640)
    source.expect_i(0x133EDC, 9, 0, 6, 32)
    # Material TEX0 and both image sets reuse the same runtime GS base pointer.
    source.expect_i(0x133EB0, 0x23, 15, 15, -8100)
    source.expect_i(0x133D9C, 0x23, 20, 10, -8100)
    source.expect_i(0x133E08, 0x23, 20, 10, -8100)
    source.expect_i(0x133B80, 9, 0, 5, 320)
    source.expect_i(0x133B9C, 9, 0, 5, 320)
    require((0x133ED8, 0x109FAC) in source.calls(0x133E94, BEGIN), 'dimension helper call missing')
    edges = [(0x2D3504, 0x2D36E4, 0x2D3464), (0x2D3464, 0x2D3504, 0x134C34),
             (0x134C34, 0x134D30, 0x1345E8), (0x1345E8, 0x134A38, 0x111844),
             (0x133D20, 0x133E94, 0x134D6C)]
    callsites = []
    for begin, end, target in edges:
        sites = [pc for pc, callee in source.calls(begin, end) if callee == target]
        require(bool(sites), f'missing source call to {target:#x}')
        callsites.append({'caller': f'0x{begin:08X}', 'callee': f'0x{target:08X}',
                          'callsites': [f'0x{pc:08X}' for pc in sites]})
    rows, count = descriptors(source)
    require(all(row['logical_rect'] == [0, 32 * i, 640, 32] and
                row['uv0_12_4'] == [8, 8] and row['uv1_12_4'] == [10248, 520] and
                row['material_slot'] == 1 for i, row in enumerate(rows)), 'retail strip layout drift')
    return {'format': 'at1-title-strip-source-witness-v1', 'elf_sha256': ELF_SHA256,
            'elf_size': ELF_SIZE, 'descriptor_instructions_executed': count,
            'source_spans': {name: {'begin': f'0x{lo:08X}', 'end_exclusive': f'0x{hi:08X}',
                                   'sha256': hashlib.sha256(source.read(lo, hi - lo)).hexdigest()}
                             for name, (lo, hi) in SPANS.items()},
            'call_chain': callsites, 'strips': rows,
            'material': {'slot': 1, 'psm': 1, 'format': 'PSMCT24', 'authored_size': [640, 32],
                         'tex0_allocation_size': [1024, 32], 'tex0_tbw': 10,
                         'upload_and_tex0_base_pointer_global': '0x0058E05C',
                         'same_texture_storage_reused_for_each_strip': True,
                         'allocation_blocks_256_bytes': 320, 'allocation_pages_8192_bytes': 10,
                         'source_bytes_per_strip': 61440},
            'sampling_witness': {'canonical_covered_y': [0, 31], 'canonical_v': [0.5, 31.5],
                                 'continuous_tail_example_y': 31.75,
                                 'continuous_tail_example_v': 32.25,
                                 'repeat_point_texel_for_example': 0,
                                 'canonical_point_texel_for_example': 31},
            'limits': {'live_game_validated': False, 'image_pixels_loaded': False,
                       'inherited_CLAMP_TEX1_verified': False,
                       'scope': 'Metadata proves ordinary CT24 title strips, not framebuffer feedback. '
                                'The opaque neutral unshifted path can use a full-image transfer instead.'}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--elf', type=Path, required=True)
    args = parser.parse_args()
    try:
        require(args.elf.stat().st_size == ELF_SIZE, 'retail ELF size mismatch')
        report = inspect(args.elf.read_bytes())
    except (OSError, ValueError) as error:
        parser.exit(2, str(error) + '\n')
    print(json.dumps(report, indent=2) + '\n', end='')


if __name__ == '__main__':
    main()
