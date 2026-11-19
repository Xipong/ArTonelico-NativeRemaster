"""Private-ELF audit of the original HiP/VU guardband; no runtime overrides.

Set AT1_ELF to the original retail ELF. The audit reads bounded source blocks,
evaluates their actual instructions, and never prints or writes game bytes.
"""
import hashlib
import os
from pathlib import Path
import struct

import pytest

ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
CAMERA = 0xC26870
FORMAT = 0x8BE348
# Upload address, loaded code size, CLIP count, bound VF, scale VF.
PROGRAMS = (
    (0x3DF5A0, 1392, 0, 0, 0), (0x3DFB20, 3080, 8, 10, 11),
    (0x3E0740, 2200, 7, 8, 9), (0x3E0FF0, 1936, 1, 7, 8),
    (0x3E1790, 6792, 7, 9, 10), (0x3E3240, 1904, 0, 0, 0),
    (0x3E39C0, 1984, 7, 8, 9), (0x3E4190, 1568, 5, 6, 7),
    (0x3E47C0, 1568, 5, 6, 7), (0x3E4DF0, 2000, 7, 8, 9),
    (0x3E55D0, 1568, 5, 6, 7), (0x3E64B0, 2152, 5, 8, 9),
)


class Elf:
    def __init__(self, source):
        self.source = source
        offset = struct.unpack_from('<I', source, 28)[0]
        size, count = struct.unpack_from('<HH', source, 42)
        self.loads = [p for i in range(count)
                      if (p := struct.unpack_from('<8I', source, offset + i * size))[0] == 1]

    def bytes(self, address, size):
        for p in self.loads:
            if p[2] <= address and address + size <= p[2] + p[4]:
                start = p[1] + address - p[2]
                return self.source[start:start + size]
        raise AssertionError(f'address outside file-backed ELF: {address:x}')

    def word(self, address):
        return struct.unpack('<I', self.bytes(address, 4))[0]


@pytest.fixture(scope='module')
def elf():
    path = os.environ.get('AT1_ELF')
    if not path:
        pytest.skip('source guardband audit requires local AT1_ELF')
    source = Path(path).read_bytes()
    assert len(source) == 9974324
    assert hashlib.sha256(source).hexdigest() == ELF_SHA
    return Elf(source)


class Block:
    """Small bounded evaluator for the actual EE arithmetic/copy witnesses.

    Unknown instructions fail. JAL is recorded after its delay slot; no game
    subroutine, I/O, or outside process executes. COP1 expressions stay symbolic.
    """
    def __init__(self, elf):
        self.elf, self.r, self.f, self.mem, self.calls = elf, [0] * 32, [0] * 32, {}, []

    def word(self, address):
        if address in self.mem:
            return self.mem[address]
        try:
            return self.elf.word(address)
        except AssertionError:
            return 0

    def run(self, start, end):
        pc, pending = start, None
        for _ in range(256):
            if not start <= pc < end:
                return
            word, previous = self.elf.word(pc), pending
            pending = None
            op, rs, rt, rd = word >> 26, (word >> 21) & 31, (word >> 16) & 31, (word >> 11) & 31
            imm = word & 65535
            signed = imm - 65536 if imm & 32768 else imm
            address = (self.r[rs] + signed) & 0xffffffff
            if op == 0:
                fn, shift = word & 63, (word >> 6) & 31
                if fn == 0: self.r[rd] = (self.r[rt] << shift) & 0xffffffff
                elif fn == 2: self.r[rd] = (self.r[rt] & 0xffffffff) >> shift
                elif fn in (0x21, 0x2d): self.r[rd] = (self.r[rs] + self.r[rt]) & 0xffffffff
                elif fn in (0x23, 0x2f): self.r[rd] = (self.r[rs] - self.r[rt]) & 0xffffffff
                elif fn == 0x24: self.r[rd] = self.r[rs] & self.r[rt]
                elif fn == 0x25: self.r[rd] = self.r[rs] | self.r[rt]
                elif fn == 8: pending = ('return', 0)
                else: raise AssertionError(f'unsupported audited SPECIAL at {pc:x}')
            elif op in (9, 0x19): self.r[rt] = address
            elif op == 0x0c: self.r[rt] = self.r[rs] & imm
            elif op == 0x0d: self.r[rt] = self.r[rs] | imm
            elif op == 0x0f: self.r[rt] = imm << 16
            elif op == 0x23: self.r[rt] = self.word(address)
            elif op == 0x2b: self.mem[address] = self.r[rt] & 0xffffffff
            elif op == 0x37: self.r[rt] = self.word(address) | (self.word(address + 4) << 32)
            elif op == 0x1e: self.r[rt] = tuple(self.word(address + i * 4) for i in range(4))
            elif op == 0x1f:
                for i, value in enumerate(self.r[rt]): self.mem[address + i * 4] = value
            elif op == 0x31:
                value = self.word(address)
                self.f[rt] = struct.unpack('<f', struct.pack('<I', value))[0] if isinstance(value, int) else value
            elif op == 0x39: self.mem[address] = self.f[rt]
            elif op == 0x11 and rs == 16 and word & 63 in (0, 1, 2, 3):
                self.f[(word >> 6) & 31] = ('+-*/'[word & 63], self.f[rd], self.f[rt])
            elif op in (4, 5):
                take = (self.r[rs] == self.r[rt]) == (op == 4)
                pending = ('branch', pc + 4 + signed * 4 if take else pc + 8)
            elif op == 3: pending = ('call', ((pc + 4) & 0xf0000000) | ((word & 0x3ffffff) << 2))
            else: raise AssertionError(f'unsupported audited instruction at {pc:x}')
            self.r[0] = 0
            pc += 4
            if previous:
                kind, target = previous
                if kind == 'return': return
                if kind == 'branch': pc = target
                if kind == 'call': self.calls.append((target, tuple(self.r[4:7])))
        raise AssertionError('audited block exceeded instruction bound')


def test_original_camera_guardband_formula(elf):
    block = Block(elf)
    block.r[16] = CAMERA
    block.mem[CAMERA + 452], block.mem[CAMERA + 456] = 'near', 'far'
    block.run(0x12C914, 0x12C970)
    delta = ('-', 'far', 'near')
    assert block.mem[CAMERA + 464] == ('/', delta, 4095.0)
    assert block.mem[CAMERA + 468] == ('/', delta, 4095.0)
    assert block.mem[CAMERA + 472] == ('*', ('+', 'far', 'near'), 0.5)
    assert block.mem[CAMERA + 476] == ('*', delta, 0.5)
    # Algebraic half-width, before normal EE floating rounding: W / scale.
    assert 4095 * 0.5 == 2047.5 > 320 * 4 / 3


def test_original_common_copy_and_vif_upload(elf):
    model, common, context, packet = 0x200000, 0x210000, 0x220000, 0x230000
    block = Block(elf)
    block.r[17] = model
    block.mem[model + 20] = common
    block.run(0x14FA14, 0x14FA28)
    assert block.calls == [(0x341EF0, (common + 224, CAMERA + 464, 0))]
    source = (0x3f800000, 0x3f800000, 0x44fff000, 0x44fff000)
    for i, value in enumerate(source): block.mem[CAMERA + 464 + 4 * i] = value
    block.run(0x341EF0, 0x341F00)
    assert tuple(block.mem[common + 224 + 4 * i] for i in range(4)) == source

    block.r[2], block.r[16] = 0, common
    block.calls.clear()
    block.run(0x335F74, 0x335F88)
    assert block.calls == [(0x32EDB8, (16, common, 52))]

    # SDK initializer selects V4_32, no IRQ, default vector count.
    block.r[2] = 0
    block.run(0x32D158, 0x32D1B0)
    assert (block.mem[FORMAT], block.mem[FORMAT + 4], block.mem[FORMAT + 8]) == (12, 0, 0xffffffff)
    # Execute the actual non-TOP DMA REF / STCYCL / UNPACK builder block.
    block.r[3], block.r[6] = context, 52
    block.r[16], block.r[17], block.r[18], block.r[19] = 52, 0xa80000, common, 16
    block.mem[0xa83710], block.mem[context + 8] = context, packet
    block.run(0x32EED0, 0x32EF40)
    assert tuple(block.mem[packet + 4 * i] for i in range(4)) == (0x30000034, common, 0x01000101, 0x6c340010)
    assert 16 + 224 // 16 == 30


def upload_code(elf, packet):
    header = elf.bytes(packet, 16)
    tag = struct.unpack_from('<Q', header)[0]
    assert tag >> 28 & 7 == 6
    stream = header[8:] + elf.bytes(packet + 16, (tag & 65535) * 16)
    code, end, pos = bytearray(16384), 0, 0
    while pos < len(stream):
        cmd = struct.unpack_from('<I', stream, pos)[0]
        pos += 4
        if cmd == 0: continue
        assert cmd >> 24 & 127 == 0x4a, 'unexpected command in pinned MPG upload'
        count, first = (cmd >> 16 & 255) or 256, (cmd & 65535) * 8
        size = count * 8
        assert first + size <= 16384 and pos + size <= len(stream)
        code[first:first + size] = stream[pos:pos + size]
        end, pos = max(end, first + size), pos + size
    return bytes(code[:end])


def vf_writes(lo, hi):
    dest, fn = hi >> 21 & 15, hi & 63
    result = []
    if fn < 0x3c: result.append((hi >> 6 & 31, 14 if fn == 0x2e else dest))
    elif 0x10 <= ((hi >> 6 & 31) * 4 + (hi & 3)) < 0x18 or (hi >> 6 & 31) * 4 + (hi & 3) == 0x1d:
        result.append((hi >> 16 & 31, dest))
    if hi & 0x80000000: return result
    if lo >> 25 == 0: result.append((lo >> 16 & 31, lo >> 21 & 15))
    if lo >> 25 == 0x40 and lo & 63 >= 0x3c and (lo >> 6 & 31) * 4 + (lo & 3) in (0x30, 0x31, 0x34, 0x36, 0x3d, 0x40, 0x41, 0x64):
        result.append((lo >> 16 & 31, lo >> 21 & 15))
    return result


def test_all_clip_programs_keep_common_qword30_inputs(elf):
    for packet, size, clip_count, bound, scale in PROGRAMS:
        code = upload_code(elf, packet)
        assert len(code) == size
        clips, bound_load, scale_load = [], None, None
        for pc in range(0, size, 8):
            lo, hi = struct.unpack_from('<II', code, pc)
            if hi & 63 >= 0x3c and (hi >> 6 & 31) * 4 + (hi & 3) == 0x1f:
                clips.append(hi >> 16 & 31)
            q30 = not hi & 0x80000000 and lo >> 25 == 0 and lo >> 11 & 15 == 0 and lo & 2047 == 30
            dest, target = lo >> 21 & 15, lo >> 16 & 31
            if q30 and target == bound and dest & 1: bound_load = pc
            elif bound_load is not None: assert (bound, 1) not in [(r, m & 1) for r, m in vf_writes(lo, hi)]
            if q30 and target == scale and dest & 8: scale_load = pc
            elif scale_load is not None: assert (scale, 8) not in [(r, m & 8) for r, m in vf_writes(lo, hi)]
        assert len(clips) == clip_count
        if clip_count:
            assert set(clips) == {bound}
            assert bound_load is not None and scale_load is not None
