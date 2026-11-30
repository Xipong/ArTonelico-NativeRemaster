#!/usr/bin/env python3
"""Execute VU0 macro programs through current and scalar translator modes.

Register results, flag reads, interlocks, memory boundary observations, yields
and completed CPU state must agree. Program syntax and helper selection are
free to change as long as those results are preserved.
"""
from pathlib import Path
import argparse
import os
import struct
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--recompiler', type=Path, default=root / 'build/tools/eerecomp')
args = parser.parse_args()
from ee_generated_fixture import execute
BASE = 0x100000

# --- instruction words
NOP = 0
JR_RA = 0x03E00008
T0, A0 = 8, 4
def addiu(reg): return 0x24000001 | reg << 21 | reg << 16
def beq(rs, rt, off): return 0x10000000 | rs << 21 | rt << 16 | off & 0xFFFF
def lw(rt, base): return 0x8C000000 | base << 21 | rt << 16
def sw(rt, base): return 0xAC000000 | base << 21 | rt << 16
def sqc2(ft, base): return 0xF8000000 | base << 21 | ft << 16
def qmfc2(rt, fs, interlock=0): return 0x48200000 | rt << 16 | fs << 11 | interlock
def cfc2(rt, reg): return 0x48400000 | rt << 16 | reg << 11
def special1(funct, dest=15, ft=1, fs=2, fd=3): return 0x4A000000 | dest << 21 | ft << 16 | fs << 11 | fd << 6 | funct
def special2(index, dest=15, ft=1, fs=2): return 0x4A000000 | dest << 21 | ft << 16 | fs << 11 | (index >> 2) << 6 | 0x3C | index & 3
VADD, VSUB, VMUL = special1(0x28), special1(0x2C), special1(0x2A)
VMADDW = special1(0x0B)                       # vmaddw: funct 0x08 + the lane
VCALLMS = special1(0x38, dest=0, ft=0, fs=0, fd=0)
VMULAX, VMADDAY, VMADDAZ = special2(0x18), special2(0x09), special2(0x0A)
VMOVE = special2(0x30)
STATUS = 16                                   # the control register with the status flags

def elf(words):
    data = bytearray(0x100 + 4 * len(words))
    data[:7] = b'\x7fELF\x01\x01\x01'
    struct.pack_into('<HHIIIIIHHHHHH', data, 16, 2, 8, 1, BASE, 52, 0, 0, 52, 32, 1, 40, 0, 0)
    struct.pack_into('<8I', data, 52, 1, 0x100, BASE, 0, 4 * len(words), 4 * len(words), 5, 4)
    struct.pack_into(f'<{len(words)}I', data, 0x100, *words)
    return bytes(data)

def translate(work, name, words, env=None):
    (work / f'{name}.elf').write_bytes(elf(words))
    out = work / f'{name}-out'
    result = subprocess.run([str(args.recompiler.resolve()), str(work / f'{name}.elf'), '--out', str(out)], capture_output=True, text=True,
                            env={**os.environ, **(env or {})})
    assert result.returncode == 0, result.stderr
    return out, '\n'.join(unit.read_text() for unit in sorted(out.glob('*unit*.cpp')))

END = [JR_RA, NOP]
# Synthetic programs place potential flag observers at every important boundary.
cases = [
    ('next sets them again', [VADD, VSUB, cfc2(T0, STATUS)] + END, [('add', '0'), ('sub', '1')]),
    ('register work in between', [VADD, VMOVE, addiu(A0), qmfc2(T0, 1), cfc2(T0, 3), VMULAX] + END, [('add', '0'), ('mulabc', '1')]),
    ('a matrix times a vector', [VMULAX, VMADDAY, VMADDAZ, VMADDW, sqc2(3, A0)] + END,
     [('mulabc', '0'), ('maddabc', '0'), ('maddabc', '0'), ('maddbc', '1')]),
    ('cfc2 of the status register', [VADD, cfc2(T0, STATUS), VSUB] + END, [('add', '1'), ('sub', '1')]),
    ('a load', [VADD, lw(T0, A0), VSUB] + END, [('add', '1'), ('sub', '1')]),
    ('a store', [VADD, sw(T0, A0), VSUB] + END, [('add', '1'), ('sub', '1')]),
    ('a vector program is called', [VADD, VCALLMS, VSUB] + END, [('add', '1'), ('sub', '1')]),
    ('qmfc2 with the interlock bit', [VADD, qmfc2(T0, 1, 1), VSUB] + END, [('add', '1'), ('sub', '1')]),
    ('the end of the function', [VADD, JR_RA, NOP], [('add', '1')]),
    # the branch goes to the vsub, so the code can be entered there: the vadd in front of the label keeps its flags
    ('a label', [beq(T0, 0, 2), NOP, VADD, VSUB] + END, [('add', '1'), ('sub', '1')]),
]

cases.append(('branch and its delay slot', [VADD, beq(T0, 0, 2), VSUB, VMUL, NOP] + END, None))
# Exercise all macro opcodes both with explicit flag readers and in straight
# line sequences where intermediate flags are not otherwise observed.
every = [special1(f) for f in range(0x30)] + [special2(i) for i in range(0x32) if i != 0x2B]
words = []
for word in every:
    words += [word, cfc2(T0, STATUS)]
cases.append(('all macro instructions', words + every + END, None))

HARNESS = r'''
namespace ps2 {
bool preempt(Cpu &c) {fixture::cpu_state(c);c.budget=1000;return true;}
}
int main() {
    register_generated_code();
    const float values[]={0.f,-0.f,1.f,-1.f,0.125f,-0.125f,32768.f,-32768.f,1e-30f,1e30f};
    for(unsigned trial=0;trial<128;++trial) {
        ps2::Cpu c{};
        for(unsigned r=1;r<32;++r) {
            c.r[r].w[0]=r+trial;c.r[r].d[1]=0x1234567890abcdefull;
            for(unsigned lane=0;lane<4;++lane)c.vu0.vf[r].f[lane]=values[(trial+r+lane)%std::size(values)];
        }
        c.vu0.vf[0].f[3]=1;
        for(unsigned lane=0;lane<4;++lane)c.vu0.acc.f[lane]=values[(trial+lane)%std::size(values)];
        c.vu0.status=(trial*37)&0xfff;c.vu0.mac=trial*127;c.vu0.clip=trial;
        c.vu0.q=0x3f800000;c.vu0.i=0x3f000000;
        c.r[4].w[0]=0x10000100;c.r[8].w[0]=trial%2;c.r[31].w[0]=0x200000;
        c.budget=int(trial%47)-3;
        assert(fixture::invoke(c,0x100000));
        while(c.pc&ps2::kUnwind)assert(fixture::invoke(c,c.pc&~ps2::kUnwind));
        assert(c.pc==0x200000);
        fixture::cpu_state(c);
    }
    std::printf("%016llx\n",static_cast<unsigned long long>(fixture::hash));
}
'''

with tempfile.TemporaryDirectory(prefix='ps2-vu0-flags-test-') as temp:
    work = Path(temp)
    for number, (name, words, _) in enumerate(cases):
        native, _ = translate(work, f'case{number}', words)
        scalar, _ = translate(work, f'scalar{number}', words, env={'PS2_VU0_HELPERS': 'old'})
        got = execute(native, HARNESS, f'case{number}-run')
        expected = execute(scalar, HARNESS, f'scalar{number}-run')
        assert got == expected, f'{name}: observable vector/flag state differs: {got} != {expected}'
        print(f'PASS {name}: 128 vector/flag/branch inputs agree with scalar execution')
