#!/usr/bin/env python3
"""Execute synthetic delay loops with and without countdown acceleration.

Every supported and refused loop shape runs through the generated registry.
Compare register state, RAM, scheduler observations and terminal state across
many counters/budgets, including bounded observations of nonterminating loops.
No assertion depends on the emitted expression or number of helper calls.
"""
from pathlib import Path
import argparse
import tempfile

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--recompiler', type=Path, default=root / 'build/tools/eerecomp')
args = parser.parse_args()
from ee_generated_fixture import execute, translate

NOP = 0
JR_RA = 0x03E00008
V0, V1 = 2, 3
def addiu(rt, rs, imm): return 0x24000000 | rs << 21 | rt << 16 | imm & 0xFFFF
def bne(rs, rt, off): return 0x14000000 | rs << 21 | rt << 16 | off & 0xFFFF
def beq(rs, rt, off): return 0x10000000 | rs << 21 | rt << 16 | off & 0xFFFF
def lw(rt, base): return 0x8C000000 | base << 21 | rt << 16
DEC = addiu(V0, V0, -1)
END = [JR_RA, NOP]

# Synthetic loop shapes, including those with observable work in the body.
cases = [
    ('bne v0, $0 over the decrement alone', [DEC, bne(V0, 0, -2), NOP] + END),
    ('with nops in the loop', [DEC, NOP, NOP, NOP, bne(V0, 0, -5), NOP] + END),
    ('nops in front of the decrement', [NOP, DEC, NOP, bne(0, V0, -4), NOP] + END),
    ('two decrements', [DEC, DEC, bne(V0, 0, -3), NOP] + END),
    ('another instruction in the loop', [DEC, lw(V1, 4), bne(V0, 0, -3), NOP] + END),
    ('the decrement is of another register', [addiu(V1, V1, -1), bne(V0, 0, -2), NOP] + END),
    ('the decrement is from another register', [addiu(V0, V1, -1), bne(V0, 0, -2), NOP] + END),
    ('a step of -2', [addiu(V0, V0, -2), bne(V0, 0, -2), NOP] + END),
    ('a delay slot that is not a nop', [DEC, bne(V0, 0, -2), addiu(V1, V1, 1)] + END),
    ('beq', [DEC, beq(V0, 0, -2), NOP] + END),
    ('bne against another register', [DEC, bne(V0, V1, -2), NOP] + END),
    # the branch at the end goes to the nop between, so the code can be entered inside the loop
    ('a label inside the loop', [DEC, NOP, bne(V0, 0, -3), NOP, beq(0, 0, -4), NOP] + END),
]

HARNESS = r'''
struct ObservationEnd {};
unsigned polls{};
namespace ps2 {
bool preempt(Cpu &c) {
    fixture::cpu_state(c);
    if(++polls==24)throw ObservationEnd{};
    c.budget=1+(polls*37)%97;
    return polls%3==0;
}
}
int main() {
    register_generated_code();
    for(unsigned trial=0;trial<256;++trial) {
        ps2::Cpu c{};
        for(unsigned i=1;i<32;++i) {
            c.r[i].w[0]=(trial*17+i*7)%31;c.r[i].d[1]=0x8877665544332211ull+i;
        }
        const unsigned counters[]={0,1,2,3,4,7,8,31,64,2000,60000,0xffffffffu};
        ps2::set32(c.r[2],counters[trial%std::size(counters)]);
        c.r[4].w[0]=0x10000100;c.r[31].w[0]=0x200000;
        c.budget=int(trial%41)-7;polls=0;
        try {
            assert(fixture::invoke(c,0x100000));
            while(c.pc&ps2::kUnwind)assert(fixture::invoke(c,c.pc&~ps2::kUnwind));
        } catch(const ObservationEnd &) {}
        fixture::cpu_state(c);
        for(unsigned i=0;i<64;++i)fixture::mix(ps2::g_ram[i]);
    }
    std::printf("%016llx\n",static_cast<unsigned long long>(fixture::hash));
}
'''

with tempfile.TemporaryDirectory(prefix='ps2-countdown-test-') as temp:
    work = Path(temp)
    for number, (name, words) in enumerate(cases):
        native = translate(args.recompiler, work, f'case{number}', words)
        reference = translate(args.recompiler, work, f'off{number}', words, env={'PS2_EE_COUNTDOWN': '0'})
        got = execute(native, HARNESS, f'case{number}-run')
        expected = execute(reference, HARNESS, f'off{number}-run')
        assert got == expected, f'{name}: scheduler/register/RAM observations differ: {got} != {expected}'
        print(f'PASS {name}: 256 starting states, matching scheduler and final observations')
