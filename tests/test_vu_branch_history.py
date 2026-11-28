"""Compare the production compact branch history to full VI snapshots."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def test_compact_vu_branch_delay(tmp_path):
    implementation = (RUNTIME / 'src/vu_micro.cpp').read_text()
    start = implementation.index('struct BranchView {')
    end = implementation.index('\nvoid lower(', start)
    assert implementation.count('BranchView::capture(r,lo,hi)') == 2
    assert implementation.count('lower(u, lo, current, target, branch, view);') == 2
    branch = implementation.index('    case 0x28: case 0x29:', end)
    branch_end = implementation.index('    default:', branch)
    assert implementation.count('view.resolve()') == 1
    source = tmp_path / 'vu_branch.cpp'
    source.write_text(r'''
#include "ps2/vu_ops.hpp"
#include <array>
#include <cassert>
#include <random>
using namespace ps2;
using namespace ps2::vu;
''' + implementation[start:end] + r'''
bool take_conditional(const BranchView &view, const Vu0Regs &r, unsigned w) {
    const auto is = (w >> 11) & 15u, it = (w >> 16) & 15u;
    constexpr std::uint32_t target = 128;
    bool taken = false;
    const auto branch_to = [&](unsigned t) { assert(t == target); taken = true; };
    switch (w >> 25) {
''' + implementation[branch:branch_end] + r'''
    default: assert(false);
    }
    return taken;
}
int main() {
    std::mt19937 rng(9373);
    unsigned delayed=0, exempt=0;
    for (unsigned trial=0;trial<100;++trial) {
        // Independent oracle keeps the complete before-images and records
        // exempt instructions as holes in the contiguous write chain.
        struct Sample { std::array<std::uint16_t,16> vi{}; unsigned reg{}; };
        std::array<Sample,4> history{};
        BranchView compact;
        Vu0Regs state{};
        for (unsigned n=0;n<1000;++n) {
            const auto reg=n<13 ? 5u : 1u+rng()%15;
            std::uint32_t lo=0,hi=0;
            switch (n<8 ? 0 : n<13 ? n-7 : rng()%7) {
                case 0: lo=0x08u<<25 | reg<<16; break;
                case 1: lo=0x14u<<25 | reg<<16; break; // exempt flag read
                case 2: lo=0x08u<<25 | reg<<16; hi=0x80000000u; break; // immediate, no lower
                case 3: lo=0x08u<<25; break; // VI0 never arms a delayed result
                case 4: lo=0x19u<<25; break;
                default: lo=rng(); hi=rng(); break;
            }
            auto oldest=0;
            const auto prior=history[0].reg;
            if(prior) {
                while(oldest+1<4 && history[oldest+1].reg==prior) ++oldest;
                ++delayed;
            }
            const auto expected = [&](unsigned operand) {
                return prior && prior==operand ? history[oldest].vi[operand] : state.vi[operand];
            };
            const unsigned left = n%16, right = trial%16;
            const auto sl = static_cast<std::int16_t>(expected(left));
            const std::array<unsigned,6> op{0x28,0x29,0x2c,0x2d,0x2e,0x2f};
            const std::array<bool,6> take{expected(left)==expected(right),
                expected(left)!=expected(right),sl<0,sl>0,sl<=0,sl>=0};
            for (unsigned i=0;i<op.size();++i)
                assert(take_conditional(compact,state,op[i]<<25 | left<<11 | right<<16)==take[i]);
            const auto step=compact.capture(state,lo,hi);
            const auto written=vi_written_reg(lo,hi);
            const bool immediate=branch_delay_exempt(lo);
            if(written&&immediate) ++exempt;
            for(unsigned h=3;h>0;--h) history[h]=history[h-1];
            std::copy_n(state.vi,16,history[0].vi.begin());
            history[0].reg=immediate ? 0u : written;
            if(written) state.vi[written]=static_cast<std::uint16_t>(rng());
            compact.commit(step);
        }
    }
    assert(delayed && exempt);
}
''')
    binary = tmp_path / 'vu_branch'
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    subprocess.run([*compiler, '-std=c++20', '-O2',
                    '-I' + str(RUNTIME / 'include'), str(source), '-o', str(binary)],
                   check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=30)
