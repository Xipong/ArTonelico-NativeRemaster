#!/usr/bin/env python3
"""Read-only C-string cross-reference candidates in the authenticated retail ELF.

Report exact source copies, direct MIPS address formation and pointer-table
references. A static candidate is not an authenticated runtime draw owner.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import struct

from game_source_bindings import load_profile

ROOT = Path(__file__).resolve().parents[1]


def address_of(image, offset, size=1):
    hits = [va + offset - off for off, va, length in image.segments
            if off <= offset and offset + size <= off + length]
    if len(hits) != 1:
        return None
    return hits[0]


def executable_ranges(image):
    # Use executable sections rather than interpreting all retail data as code.
    shoff, = struct.unpack_from('<I', image.data, 32)
    entsize, count = struct.unpack_from('<HH', image.data, 46)
    if not shoff or entsize != 40 or not count or shoff + entsize * count > len(image.data):
        raise ValueError('ELF executable section table unavailable')
    for i in range(count):
        _, kind, flags, va, off, size, _, _, _, _ = struct.unpack_from(
            '<10I', image.data, shoff + entsize * i)
        if kind == 1 and flags & 4 and size and not (va & 3 or size & 3):
            if image.offset(va, size) != off:
                raise ValueError('executable section mapping drift')
            yield va, off, size


def signed16(word):
    return (word & 0xffff) - (0x10000 if word & 0x8000 else 0)


def register_write(word):
    op, rt, rd = word >> 26, (word >> 16) & 31, (word >> 11) & 31
    if op == 0:
        funct = word & 63
        return rd if funct not in (8, 12, 13, 17, 19, 24, 25, 26, 27) else None
    if op in (2, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17) or 0x28 <= op <= 0x2f or op >= 0x38:
        return None
    if op == 3:
        return 31
    return rt


def transfer_boundary(word):
    op = word >> 26
    rs, rt = (word >> 21) & 31, (word >> 16) & 31
    return (op in (2, 3) or (op == 0 and (word & 63) in (8, 9)) or
            (op in (4, 0x14) and rs == rt))


def address_references(words, start, targets):
    """Bounded linear candidates; branch paths and indirect calls need review."""
    high = {v >> 16 for v in targets} | {((v + 0x8000) >> 16) & 0xffff for v in targets}
    for i, ins in enumerate(words):
        if ins >> 26 != 15 or (ins & 0xffff) not in high:
            continue
        if i and transfer_boundary(words[i-1]):
            # No linear continuation after a LUI in the transfer's delay slot.
            continue
        reg = (ins >> 16) & 31
        if not reg:
            continue
        base = (ins & 0xffff) << 16
        for j in range(i + 1, min(i + 33, len(words))):
            word = words[j]
            op, rs, rt = word >> 26, (word >> 21) & 31, (word >> 16) & 31
            if rs == reg and op in (8, 9, 13, 24, 25, 0x1e, 0x1f, *range(0x20, 0x30), 0x37, 0x3f):
                target = (base | (word & 0xffff)) if op == 13 else (base + signed16(word)) & 0xffffffff
                if target in targets:
                    yield i, j, target
            if register_write(word) == reg:
                break
            # Follow the delay slot of a call or unconditional transfer.
            # Do not treat registers as surviving an arbitrary callee.
            if transfer_boundary(words[j-1]):
                break


def pointer_slots(image, targets, code_ranges):
    slots = {}
    for target in targets:
        needle = struct.pack('<I', target)
        for off, va, size in image.segments:
            at = off
            while True:
                at = image.data.find(needle, at, off + size)
                if at < 0:
                    break
                address = va + at - off
                if not address & 3 and not any(lo <= address < hi for lo, hi in code_ranges):
                    slots[address] = target
                at += 1
    return slots


def inspect(data, file_offset, authored):
    profile = load_profile()
    image = profile.validate(data)
    row = authored['targets'][f'{profile.serial}:ui/cstr/{file_offset:08x}']
    va = address_of(image, file_offset)
    if va is None:
        raise ValueError('source offset is not uniquely mapped')
    source = image.cstring(va)
    if hashlib.sha256(source).hexdigest() != row['source_sha256']:
        raise ValueError('source C-string identity drift')
    copies = {}
    at = 0
    # Prefix search also finds format strings that extend this literal.
    while True:
        at = data.find(source[:-1], at)
        if at < 0:
            break
        address = address_of(image, at, len(source)-1)
        if address is not None:
            copies[address] = {'offset': f'{at:08x}', 'exact_nul': data[at+len(source)-1:at+len(source)] == b'\0'}
        at += 1
    if len(copies) > 64:
        raise ValueError('too many source occurrences for bounded audit')
    sections = list(executable_ranges(image))
    code_ranges = [(va, va+size) for va, _, size in sections]
    first = pointer_slots(image, copies, code_ranges)
    second = pointer_slots(image, first, code_ranges)
    # A descriptor may be referenced by its base, not its pointer field.
    # These are deliberately labelled as nearby candidates, not proof.
    nearby = {slot-delta for slot in first for delta in range(4, 49, 4) if slot >= delta}
    direct = set(copies) | set(first) | set(second)
    targets = direct | nearby
    refs = []
    for start, off, size in sections:
        words = tuple(w for w, in struct.iter_unpack('<I', memoryview(data)[off:off+size]))
        for i,j,target in address_references(words,start,targets):
            # Keep a bounded disassembly window with raw instruction words,
            # all direct calls and the exact delay slots, not retail assets.
            lo,hi=max(0,i-5),min(len(words),j+21)
            calls = []
            for k in range(lo,hi):
                if words[k] >> 26 == 3:
                    pc=start+4*k
                    dest=((pc+4)&0xf0000000)|((words[k]&0x03ffffff)<<2)
                    calls.append([f'{pc:08x}',f'{dest:08x}',f'{words[k+1]:08x}' if k+1<len(words) else None])
            refs.append({'lui_pc':f'{start+4*i:08x}','low_pc':f'{start+4*j:08x}',
                         'target':f'{target:08x}','kind':'exact' if target in direct else 'near_pointer_field',
                         'calls':calls,'words':[[f'{start+4*k:08x}',f'{words[k]:08x}'] for k in range(lo,hi)]})
    refs.sort(key=lambda x:(x['kind']!='exact',x['low_pc']))
    return {'elf_sha256':profile.elf_sha256,'source_va':f'{va:08x}',
            'source_sha256':row['source_sha256'],'source':source[:-1].decode('cp932'),
            'translation':row['parts'], 'copies':{f'{k:08x}':v for k,v in copies.items()},
            'pointer_slots':{f'{k:08x}':f'{v:08x}' for k,v in first.items()},
            'second_level_slots':{f'{k:08x}':f'{v:08x}' for k,v in second.items()},
            'reference_count':len(refs),'references':refs[:40],
            'limitation':'Static xrefs only, no runtime caller or admission proof.'}


def self_test():
    # Includes signed low halves, a different destination register, a call
    # delay slot, and a base register clobber.
    target=0x0094d7a8
    lui=(15<<26)|(5<<16)|0x95
    addiu=(9<<26)|(5<<21)|(6<<16)|0xd7a8
    jump=2<<26
    jal=3<<26
    assert list(address_references([lui,jal,addiu],0,{target}))==[(0,2,target)]
    assert list(address_references([lui,jump,addiu],0,{target}))==[(0,2,target)]
    assert not list(address_references([jump,lui,addiu],0,{target}))
    assert not list(address_references([jal,lui,addiu],0,{target}))
    assert not list(address_references([lui,jump,0,addiu],0,{target}))
    assert not list(address_references([4<<26,lui,addiu],0,{target}))
    assert not list(address_references([lui, (9<<26)|(5<<16)|1,addiu],0,{target}))
    ori=(13<<26)|(5<<21)|(6<<16)|0xd7a8
    assert list(address_references([(15<<26)|(5<<16)|0x94,ori],0,{target}))==[(0,1,target)]


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--elf',type=Path,default=ROOT/'game-data/boot.elf')
    parser.add_argument('--offset',type=lambda value:int(value,16),required=True)
    parser.add_argument('--targets',type=Path,default=ROOT/'localization/ru-campaign/ui.targets.json')
    args=parser.parse_args()
    self_test()
    result=inspect(args.elf.read_bytes(),args.offset,json.loads(args.targets.read_bytes()))
    print(json.dumps(result,ensure_ascii=False,indent=2))


if __name__=='__main__':
    main()
