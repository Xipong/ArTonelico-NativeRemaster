"""Exact Q predecessor order and cache lifetime, without PLAYER or assets."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime/runtime'


def test_vu_q_branch_index(tmp_path):
    micro = (RUNTIME / 'src/vu_micro.cpp').read_text()
    read_q = micro[micro.index('struct QDelay {'):micro.index('\nstd::uint64_t g_reported')]
    source = tmp_path / 'q_branch_index.cpp'
    source.write_text(r'''
#include "ps2/vu_ops.hpp"
#include <random>

using namespace ps2;
using namespace ps2::vu;
using Word = std::array<std::uint32_t,2>;

// The prior implementation rescanned this full ascending list for each
// predecessor query. Ordering matters at the bounded traversal cutoff.
struct LinearBranches {
    std::vector<std::pair<unsigned,unsigned>> edges;
    LinearBranches(const Word *words,unsigned mask) {
        for(unsigned at=0;at<=mask;at+=8) {
            const auto [lo,hi]=words[at/8];
            if(!(hi&0x80000000u) && is_branch(lo) && !is_jump_register(lo))
                edges.emplace_back(branch_target(lo,at,mask),(at+8)&mask);
        }
    }
    struct Cursor {
        const LinearBranches *owner{};
        unsigned target{};
        std::size_t n{};
        explicit operator bool() const {return n!=0;}
        unsigned pop() {
            const auto result=owner->edges[--n].second;
            seek();
            return result;
        }
        void seek() {
            while(n && owner->edges[n-1].first!=target)--n;
        }
    };
    Cursor reverse(unsigned at,unsigned mask) const {
        Cursor c{this,at&mask,edges.size()};
        c.seek();
        return c;
    }
};
alignas(16) std::uint8_t g_vu0_code[4096]{},g_vu1_code[16384]{};
std::uint64_t g_generation[]={1,1};
struct Unit { std::uint8_t *code; unsigned code_mask; };
''' + read_q + r'''
int main() {
    constexpr unsigned waitq=(0x40u<<25)|(0xEu<<6)|0x3Fu;
    constexpr unsigned div=(0x40u<<25)|(0xEu<<6)|0x3Cu;
    constexpr unsigned q_upper=0x1Cu;
    std::mt19937 rng(0x820013);
    QBranchIndex index;
    std::array<unsigned,3> classes{};
    for(unsigned mask:{4095u,16383u}) {
        const auto count=(mask+1)/8;
        std::vector<Word> words(count);
        // The final instruction jumps across the code-memory boundary. Its
        // wrapped delay slot and the target's E delay are both reachable,
        // but traversal order must not affect the canonical AOT key order.
        words.back()={(0x20u<<25)|2u,0u};
        words[2]={0u,0x40000000u};
        const auto *wrap=reinterpret_cast<const std::uint8_t*>(words.data());
        assert((reachable(wrap,mask,mask-7)==std::vector<unsigned>{0,16,24,mask-7}));
        for(unsigned iteration=0;iteration<24;++iteration) {
            std::fill(words.begin(),words.end(),Word{});
            for(unsigned k=8;k<count;k+=11) {
                const unsigned dist=unsigned(rng()%47)+2048-23;
                const auto kind=std::array{0x20u,0x21u,0x24u,0x25u,0x28u,0x29u,0x2du}[rng()%7];
                words[k]={(kind<<25)|(dist&2047u),(rng()%5==0?0x80000000u:0u)};
            }
            words[count-1]={0x28u<<25,0u}; // slot and target wrap to zero
            words[0]={div,0};
            words[1]={0,q_upper}; // old Q unless another path proves new
            words[4]={waitq,q_upper};
            words[5]={0,q_upper};
            if(iteration&1) { // two incoming branch slots and a fallthrough
                words[0]={0u,0u};
                words[12]={(0x28u<<25)|(2048u-12u),0u};
                words[13]={div,0u};
                words[15]={(0x28u<<25)|(2048u-15u),0u};
                words[16]={waitq,0u};
            }
            const auto *code=reinterpret_cast<const std::uint8_t*>(words.data());
            const LinearBranches prev(words.data(),mask);
            index.rebuild(code,mask); // reuse the same index even when shrinking
            for(unsigned i=0;i<count;++i) {
                std::vector<unsigned> a,b;
                for(auto c=index.reverse(i*8,mask);c;)a.push_back(c.pop());
                for(auto c=prev.reverse(i*8,mask);c;)b.push_back(c.pop());
                assert(a==b);
            }
            for(unsigned i=0;i<80;++i) {
                const auto pc=i<8 ? i*8 : (rng()%count)*8;
                const auto a=q_read_kind_with_branches(code,mask,pc,[&]() -> const auto & {return index;});
                const auto b=q_read_kind_with_branches(code,mask,pc,[&]() -> const auto & {return prev;});
                assert(a==b);
                ++classes[a];
            }
            assert(q_read_kind(code,mask,32)==kQNew);
        }
    }
    assert(classes[kQOld] && classes[kQNew] && classes[kQDynamic]);

    std::array<Word,512> cycle{};
    for(unsigned i=0;i<cycle.size();++i)
        cycle[i]={(0x28u<<25)|((2048u-i-1u)&2047u),0u};
    const auto *bytes=reinterpret_cast<const std::uint8_t*>(cycle.data());
    assert(q_read_kind(bytes,4095,0)==kQDynamic);

    // The actual runtime read entry avoids rebuilding for WAITQ, shares the
    // built index across new PCs and invalidates only the mutated unit.
    Unit units[]={{g_vu0_code,4095},{g_vu1_code,16383}};
    const auto put=[](Unit u,unsigned pc,unsigned value){std::memcpy(u.code+pc,&value,4);};
    const auto read=[](Unit u,unsigned pc){
        Vu0Regs r{};
        vuops::FlagPipe p;
        p.q_pending=true;p.q_ready=255;p.q_value=5;
        read_q(u,p,r,pc,q_upper);
    };
    put(units[0],0,waitq);
    read(units[0],0);
    assert(g_q_branches[0].generation==0);
    put(units[0],4088,0x28u<<25); // slot zero, target zero
    read(units[0],8);
    read(units[0],16);
    assert(g_q_branches[0].generation==1 && g_q_branches[1].generation==0);
    auto zero=g_q_branches[0].index.reverse(0,4095);
    assert(zero && zero.pop()==0 && !zero);
    read(units[1],8);
    assert(g_q_branches[1].generation==1);
    put(units[0],4088,0);
    ++g_generation[0];
    read(units[0],8); // an already-classified PC must still refresh
    assert(g_q_branches[0].generation==2 && g_q_branches[1].generation==1);
    assert(!g_q_branches[0].index.reverse(0,4095));
}
''')
    obj = tmp_path / 'q_branch_index'
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    subprocess.run([*compiler, '-O2', '-std=c++20', '-I'+str(RUNTIME/'include'),
                    str(source), '-o', str(obj)], check=True, timeout=90)
    subprocess.run([obj], check=True, timeout=30)
