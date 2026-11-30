#!/usr/bin/env python3
"""Repeated VU compilation preserves usable programs and removes stale entries.

Run each produced registry after adding, re-recording and removing synthetic
programs. The same input must not rewrite identical output; grouping, names,
ordering and the number of generated files are not part of the contract.
"""
from pathlib import Path
import argparse
import os
import struct
import subprocess
import sys
import tempfile

from vu_generated_fixture import execute

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--vurecomp', type=Path, default=None)
args = parser.parse_args()
tool = args.vurecomp
if tool is None:
    for name in ('build/tools/vurecomp.exe', 'build/tools/vurecomp'):
        if (root / name).exists():
            tool = root / name
            break
if tool is None or not tool.exists():
    sys.exit('vurecomp not found: build it (ninja -C build/tools vurecomp) or pass --vurecomp')

MASK = 16383
FNV = 0x100000001B3
M64 = (1 << 64) - 1
NOP_UPPER, NOP_LOWER = 0x000002FF, 0x8000033C
E_BIT = 0x40000000


# --- the key of a program, as runtime/include/ps2/vu_ops.hpp reachable() and program_key() make it (these programs have no branches)
def reachable(code, entry):
    out, pc, stop_after = [], entry & MASK, -1
    while True:
        out.append(pc)
        if stop_after == 0:
            break
        if stop_after > 0:
            stop_after -= 1
        hi = struct.unpack_from('<I', code, pc + 4)[0]
        if hi & E_BIT:
            stop_after = 0
        pc = (pc + 8) & MASK
    return sorted(out)


def key_of(code, entry):
    h = 0xCBF29CE484222325 ^ entry
    for pc in reachable(code, entry):
        lo, hi = struct.unpack_from('<II', code, pc)
        for v in (pc, lo, hi):
            for i in range(4):
                h = ((h ^ ((v >> (i * 8)) & 0xFF)) * FNV) & M64
    return h


def iaddiu(it, is_, imm):
    return (0x08 << 25) | (((imm >> 11) & 0xF) << 21) | (it << 16) | (is_ << 11) | (imm & 0x7FF)


def program(image, at, tag, jump_to=None):
    """Four pairs at `at`: [jump constant or nothing], a pair that makes this program differ from the others (`tag`), the end (E bit), its delay slot."""
    pairs = [(NOP_UPPER, iaddiu(1, 0, jump_to // 8) if jump_to is not None else NOP_LOWER),
             (NOP_UPPER, iaddiu(2, 1, tag)),
             (NOP_UPPER | E_BIT, NOP_LOWER),
             (NOP_UPPER, NOP_LOWER)]
    for n, (hi, lo) in enumerate(pairs):
        struct.pack_into('<II', image, at + n * 8, lo, hi)


TAIL = 0x1000  # where a jump target program sits in the image of the program that jumps to it


def recording(folder, index, entry, tag, jump_to=None, tail_only=False):
    image = bytearray(16384)
    if tail_only:
        program(image, TAIL, 900)
        entry = TAIL
    else:
        program(image, entry, tag, jump_to)
        if jump_to is not None:
            program(image, jump_to, 900)
    name = '%016X_%04X.bin' % (key_of(image, entry), entry)
    path = folder / name
    path.write_bytes(bytes(image))
    stamp = 1_700_000_000_000_000_000 + index * 1_000_000_000  # one second apart, in recording order
    os.utime(path, ns=(stamp, stamp))
    return path


def run(folder, out):
    done = subprocess.run([str(tool), str(folder), str(out)], capture_output=True, text=True)
    if done.returncode != 0:
        sys.exit('vurecomp failed:\n' + done.stdout + done.stderr)
    return done.stdout.strip()


def snapshot(out):
    return {p.name: (p.read_bytes(), p.stat().st_mtime_ns) for p in out.iterdir() if p.is_file()}


failures = []


def check(ok, what):
    print(('PASS  ' if ok else 'FAIL  ') + what)
    if not ok:
        failures.append(what)


def observe(out, expected, name):
    cases = ','.join(f'{{0x{key:x}ull,{value}}}' for key, value in expected.items())
    program = r'''
int main() {
    register_generated_vu();
    struct Expected {std::uint64_t key;unsigned result;};
    const Expected expected[]={CASES};
    assert(fixture::programs.size()==std::size(expected));
    for(const auto &want:expected) {
        const auto entry=std::find_if(fixture::programs.begin(),fixture::programs.end(),
            [&](const auto &p){return p.key==want.key&&p.unit==1;});
        assert(entry!=fixture::programs.end());
        ps2::Vu0Regs registers{};std::array<std::uint8_t,16384> memory{};
        entry->function(registers,memory.data());
        assert(registers.vi[2]==want.result);
        assert(std::all_of(memory.begin(),memory.end(),[](auto v){return v==0;}));
    }
}
'''
    execute(out,program.replace('CASES',cases),name)

with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    rec, out = tmp / 'vu1', tmp / 'generated'
    rec.mkdir()
    made = []
    expected = {}

    def add(count, **kw):
        for _ in range(count):
            n = len(made)
            made.append(recording(rec, n, 0x100 + (n % 5) * 0x40, 1 + n, **kw))
            expected[int(made[-1].stem.split("_")[0],16)] = 1+n

    # run 1: 24 programs; the sixth jumps to a program of its own that it carries at TAIL (a jump target)
    add(5)
    made.append(recording(rec, 5, 0x100 + 5 * 0x40, 6, jump_to=TAIL))
    expected[int(made[-1].stem.split("_")[0],16)] = TAIL//8+6
    tail_image=made[-1].read_bytes()
    expected[key_of(tail_image,TAIL)] = 900
    add(18)
    print(run(rec, out))
    first = snapshot(out)
    observe(out,expected,'first')
    # 1. nothing new: nothing written
    run(rec, out)
    again = snapshot(out)
    check(again == first, 'a second run with nothing new writes no file (text and time stamp as before)')

    # Newly recorded programs become executable without changing older results.
    add(12)
    run(rec, out)
    observe(out,expected,'added')

    # A standalone recording may have the same code identity as an existing
    # jump target; the final registry must still have one usable function.
    made.append(recording(rec, len(made), 0, 0, tail_only=True))
    run(rec, out)
    observe(out,expected,'duplicate-target')

    # 4. recordings taken away (the newest 8): the file they filled is gone, nothing else is left behind
    # The separately recorded target remains reachable from its earlier caller.
    removed = made[-8:]
    for path in removed:
        path.unlink()
        if int(path.stem.split('_')[0],16)!=key_of(tail_image,TAIL):
            expected.pop(int(path.stem.split('_')[0],16))
    run(rec, out)
    observe(out,expected,'removed')
    check(True,'all retained entries execute and removed entries are absent')

print('vurecomp incremental: %d failed' % len(failures))
sys.exit(1 if failures else 0)

